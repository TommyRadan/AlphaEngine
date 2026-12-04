// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file localization.hpp
 * @brief The game's text in every locale it ships, the locale it shows,
 *        and the UI labels that follow a change of locale.
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <assets/string_table.hpp>
#include <core/export.hpp>

namespace assets
{
    struct asset_database;
}
namespace core
{
    struct event_bus;
}

namespace runtime
{
    struct scene_manager;
    struct ui_element_component;

    /**
     * @brief Emitted on the engine's event bus once the locale changed, after
     *        the UI labels that name a text key show the new locale's text.
     */
    struct locale_changed
    {
        /** @brief The locale now shown. */
        std::string locale;
        /** @brief The locale shown before. */
        std::string previous;
    };

    /**
     * @brief The text of every locale the game's string tables hold
     *        (assets/string_table.hpp), looked up by key in the current
     *        locale.
     *
     * The engine owns one (@c engine_services::localization): at start-up it
     * reads every string table the asset database lists (the cooked form in
     * cooked content), sets the default locale and the locale from the
     * @c localization settings, and its UI labels that name a text key
     * (@ref ui_element_component::set_text_key) show that key's text and
     * follow every later @ref set_locale.
     *
     * @ref text looks a key up in the current locale, then in each locale it
     * falls back to (@c assets::parent_locale: @c "pt-br" falls back to
     * @c "pt"), then the same for the default locale; a key none of them
     * holds is answered with the key itself, which is logged once per key
     * and locale, so a missing translation shows on screen as its key.
     * Every locale is compared as @c assets::normalize_locale writes it.
     *
     * Main thread only.
     */
    class ALPHA_API localization
    {
    public:
        /** @brief The default locale when the settings name none. */
        static constexpr std::string_view fallback_default_locale = "en";

        localization();

        /** @brief Emits @ref locale_changed on @p events from then on; none when null. */
        void set_event_bus(core::event_bus* events) noexcept
        {
            m_events = events;
        }

        /**
         * @brief Adds @p table's text to its locale's, @p source naming it in
         *        the log; a key the locale holds already keeps its text, and
         *        the duplicate is logged. The labels with a text key take
         *        their text again, as after @ref set_locale.
         */
        void add_table(const assets::string_table& table, std::string_view source = {});

        /**
         * @brief Reads every string table @p database lists through the
         *        virtual filesystem, the cooked file in its place where the
         *        record names one, and adds it; a table that does not read
         *        is logged and left out. Returns how many were added.
         */
        std::size_t load(const assets::asset_database& database);

        /** @brief Drops every table; the locales stay as they are, and the labels with a text key show their keys. */
        void clear();

        /**
         * @brief The locale @ref text falls back to; false, with a warning,
         *        and the default kept when @p locale is not a language tag.
         *        The labels with a text key take their text again.
         */
        bool set_default_locale(std::string_view locale);

        /** @brief The default locale, normalised. */
        const std::string& default_locale() const noexcept
        {
            return m_default_locale;
        }

        /**
         * @brief Shows @p locale from now on (the default locale when empty):
         *        every UI label of @p scenes, when given, that names a text
         *        key takes its text in the new locale, then
         *        @ref locale_changed is emitted. False, with a warning, and
         *        the locale kept when @p locale is not a language tag; a
         *        locale no table holds is accepted, with a warning, and
         *        shows the default locale's text.
         */
        bool set_locale(std::string_view locale);

        /** @brief The locale shown, normalised. */
        const std::string& locale() const noexcept
        {
            return m_locale;
        }

        /** @brief The locales the tables hold, in order. */
        std::vector<std::string> locales() const;

        /**
         * @brief Whether a table holds @p locale or a locale it falls back
         *        to (@c "zh" for @c "zh-Hant-TW"), short of the default.
         */
        bool holds_locale(std::string_view locale) const;

        /** @brief Whether @p locale's own tables hold @p key, with no fallback. */
        bool has(std::string_view key, std::string_view locale) const;

        /** @brief @p key's text in the current locale or one it falls back to; @c std::nullopt for none. */
        std::optional<std::string> find(std::string_view key) const;

        /** @brief @p key's text in the current locale or one it falls back to; @p key itself for none. */
        std::string text(std::string_view key) const;

        /** @brief Moves whenever the locale or the text changes. */
        std::uint64_t revision() const noexcept
        {
            return m_revision;
        }

        /** @brief The scenes whose labels @ref set_locale updates; none when null. */
        void set_scenes(scene_manager* scenes) noexcept
        {
            m_scenes = scenes;
        }

    private:
        // Gives the labels of m_scenes with a text key their text again.
        void apply_to_scenes() const;

        // The text of a key in one locale and the ones it falls back to.
        const std::string* lookup(std::string_view key, std::string_view locale) const;

        std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>> m_tables;
        std::string m_default_locale{fallback_default_locale};
        std::string m_locale{fallback_default_locale};
        std::uint64_t m_revision{0};
        core::event_bus* m_events{nullptr};
        scene_manager* m_scenes{nullptr};
        // Keys reported missing, as "<locale>\n<key>", so each is logged once.
        mutable std::set<std::string, std::less<>> m_reported_missing;
    };

    /**
     * @brief Sets the text of @p ui's label to its text key's text in
     *        @p strings; nothing for a component with no key or no label.
     */
    ALPHA_API void apply_text_key(ui_element_component& ui, const localization& strings);

    /** @brief @ref apply_text_key for every UI element of every scene of @p scenes. */
    ALPHA_API void apply_text_keys(scene_manager& scenes, const localization& strings);
} // namespace runtime
