// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_settings.hpp
 * @brief Settings sections of a game's or a plugin's own: values the game
 *        declares once, which resolve through the same layers as the
 *        engine's settings and show in @c --help beside them.
 *
 * A game module or a plugin adds a section to the application from its
 * registration function, before @c app::application::run, and describes
 * each field of a struct it owns:
 * @code
 * struct greeter_settings
 * {
 *     std::string message{"hello"};
 *     unsigned int repeat{1};
 * };
 * greeter_settings g_greeter;
 *
 * void register_greeter(alpha::application& application)
 * {
 *     alpha::settings_section& section = application.add_settings("greeter");
 *     section.add_text("message", g_greeter.message)
 *         .with_env("ALPHAENGINE_GREETER_MESSAGE")
 *         .with_cli("--greeter-message")
 *         .with_help("what the greeter says");
 *     section.add_count("repeat", g_greeter.repeat, 1, 10);
 * }
 * @endcode
 * @c run resolves the section with the engine's (@c core::load_settings):
 * the compiled default the struct holds, then the project's @c settings
 * (@c "greeter": { "message": ... } in project.json), then the user's
 * @c settings.json, then the environment variable, then the command line,
 * each overriding the one before; a value of the wrong type or out of its
 * range is warned about and skipped. The game's code reads its struct from
 * then on (a game module's bootstrap, say). Environment variables are named
 * @c ALPHAENGINE_<SECTION>_<KEY> and flags @c --<section>-<key>, as the
 * engine's are.
 *
 * A section whose name is the engine's or one added already, a field whose
 * environment variable or flag another field has, and a flag that does not
 * start with @c -- are refused: @c run logs each and does not start. A
 * section added once @c run has resolved the settings throws
 * @c std::logic_error.
 */

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace core
{
    struct settings_field;
    class settings_registry;
} // namespace core

namespace app
{
    class settings_section;

    /**
     * @brief One field of a @ref settings_section, as it is added: every
     *        field reads from the JSON layers, and these add its other
     *        surfaces.
     */
    class ALPHA_API settings_entry
    {
    public:
        /** @brief Reads the field from the environment variable @p name too. */
        settings_entry& with_env(std::string name);

        /** @brief Reads the field from the command-line flag @p flag too (@c --flag @c <value>). */
        settings_entry& with_cli(std::string flag);

        /** @brief Describes the field in @c --help, beside its flag (a field with no flag shows none). */
        settings_entry& with_help(std::string description);

    private:
        friend class settings_section;
        settings_entry(settings_section& section, std::size_t index) noexcept;

        settings_section* m_section;
        std::size_t m_index;
    };

    /**
     * @brief A settings section of a game's or a plugin's own (see the file
     *        notes): the fields under one top-level key of the settings
     *        documents, each backed by a value the caller owns, which must
     *        outlive the application.
     */
    class ALPHA_API settings_section
    {
    public:
        /** @brief An empty section named @p name. */
        explicit settings_section(std::string name);
        ~settings_section();

        settings_section(const settings_section&) = delete;
        settings_section& operator=(const settings_section&) = delete;
        settings_section(settings_section&&) = delete;
        settings_section& operator=(settings_section&&) = delete;

        /** @brief The section's name, its key in the settings documents. */
        const std::string& name() const noexcept
        {
            return m_name;
        }

        /** @brief A boolean field @p key, backed by @p value. */
        settings_entry add_flag(std::string key, bool& value);

        /** @brief A whole-number field @p key in [@p min, @p max], backed by @p value. */
        settings_entry add_count(std::string key, unsigned int& value, unsigned int min, unsigned int max);

        /** @brief A number field @p key in [@p min, @p max], backed by @p value. */
        settings_entry add_number(std::string key, float& value, float min, float max);

        /** @brief A text field @p key, backed by @p value. */
        settings_entry add_text(std::string key, std::string& value);

        /** @brief What is wrong with the section's fields (a repeated key, a flag without @c --); empty when nothing.
         */
        const std::vector<std::string>& errors() const noexcept
        {
            return m_errors;
        }

        /**
         * @brief Registers the section with @p registry, which resolves it.
         *        False, with the reasons appended to @p errors and nothing
         *        registered, when a section of @p registry has the name, or
         *        a field of one has an environment variable or flag a field
         *        of this section has.
         */
        bool register_with(core::settings_registry& registry, std::vector<std::string>& errors) const;

        /** @brief The @c --help lines of the section's fields that have a flag. */
        std::string help_lines() const;

    private:
        friend class settings_entry;

        // Appends @p field, noting a key that is empty or taken.
        settings_entry add(core::settings_field field);

        std::string m_name;
        std::vector<std::unique_ptr<core::settings_field>> m_fields;
        std::vector<std::string> m_errors;
    };

    /**
     * @brief The settings sections a game adds to its application (see the
     *        file notes): refuses a name the engine's sections or an added
     *        one have, and any section once the settings are resolved.
     */
    class ALPHA_API game_settings
    {
    public:
        /** @brief No sections; @p reserved are the names of the engine's sections. */
        explicit game_settings(std::vector<std::string> reserved);
        ~game_settings();

        game_settings(const game_settings&) = delete;
        game_settings& operator=(const game_settings&) = delete;
        game_settings(game_settings&&) = delete;
        game_settings& operator=(game_settings&&) = delete;

        /**
         * @brief Adds the section @p name. A name the engine's sections or an
         *        added one have is refused (see @ref errors): the section
         *        returned takes fields but is never registered.
         * @throws std::logic_error once @ref seal has run.
         */
        settings_section& add(std::string name);

        /** @brief Refuses every later @ref add: the settings are being resolved. */
        void seal() noexcept
        {
            m_sealed = true;
        }

        /**
         * @brief Registers every section that was not refused with
         *        @p registry, after the engine's. False, with every reason in
         *        @ref errors, when any section or field is refused.
         */
        bool register_with(core::settings_registry& registry);

        /** @brief Why sections or fields were refused, in the order it was found. */
        const std::vector<std::string>& errors() const noexcept
        {
            return m_errors;
        }

        /** @brief The @c --help lines of every section's fields. */
        std::string help_lines() const;

    private:
        std::vector<std::string> m_reserved;
        std::vector<std::unique_ptr<settings_section>> m_sections;
        std::vector<const settings_section*> m_refused;
        std::vector<std::string> m_errors;
        bool m_sealed{false};
    };
} // namespace app
