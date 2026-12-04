// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/game_settings.hpp>

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <core/log.hpp>
#include <core/settings_registry.hpp>

namespace app
{
    namespace
    {
        // The column the descriptions of --help start in, as the engine's do.
        constexpr std::size_t k_help_column = 27;

        // The text of @p field's value, for the resolved-settings log line.
        std::string value_text(const core::settings_field& field)
        {
            switch (field.kind)
            {
            case core::settings_value_kind::flag:
                return core::on_off(field.flag_ref(nullptr));
            case core::settings_value_kind::count:
                return std::to_string(field.count_ref(nullptr));
            case core::settings_value_kind::number:
                return std::to_string(field.number_ref(nullptr));
            case core::settings_value_kind::text:
                return "'" + field.text_ref(nullptr) + "'";
            case core::settings_value_kind::choice:
                break;
            }
            return {};
        }

        // Whether a field of @p registry has @p field's environment variable
        // or flag; the clash, described, in @p clash.
        bool clashes(const core::settings_registry& registry, const core::settings_field& field, std::string& clash)
        {
            for (const auto& section : registry.sections())
            {
                for (const core::settings_field& other : section->fields)
                {
                    if (field.env_name.has_value() && other.env_name == field.env_name)
                    {
                        clash =
                            "the environment variable " + *field.env_name + " of " + section->name + "." + other.key;
                        return true;
                    }
                    if (field.cli_flag.has_value() && other.cli_flag == field.cli_flag)
                    {
                        clash = "the flag " + *field.cli_flag + " of " + section->name + "." + other.key;
                        return true;
                    }
                }
            }
            return false;
        }
    } // namespace

    settings_entry::settings_entry(settings_section& section, std::size_t index) noexcept
        : m_section{&section}, m_index{index}
    {
    }

    settings_entry& settings_entry::with_env(std::string name)
    {
        m_section->m_fields[m_index]->with_env(std::move(name));
        return *this;
    }

    settings_entry& settings_entry::with_cli(std::string flag)
    {
        core::settings_field& field = *m_section->m_fields[m_index];
        if (!flag.starts_with("--") || flag.size() < 3)
        {
            m_section->m_errors.push_back("the flag '" + flag + "' of " + m_section->m_name + "." + field.key +
                                          " does not start with --");
            return *this;
        }
        field.with_cli(std::move(flag),
                       field.kind == core::settings_value_kind::flag ? core::settings_cli_style::presence
                                                                     : core::settings_cli_style::value);
        return *this;
    }

    settings_entry& settings_entry::with_help(std::string description)
    {
        core::settings_field& field = *m_section->m_fields[m_index];
        field.help_line = std::move(description);
        return *this;
    }

    settings_section::settings_section(std::string name) : m_name{std::move(name)} {}

    settings_section::~settings_section() = default;

    namespace
    {
        // A field of @p kind keyed @p key, its value read and written through @p ref.
        template<typename Value>
        core::settings_field make_field(std::string key, core::settings_value_kind kind, Value& value)
        {
            core::settings_field field;
            field.key = std::move(key);
            field.kind = kind;
            Value* target = &value;
            const auto ref = [target](void*) -> Value& { return *target; };
            if constexpr (std::is_same_v<Value, bool>)
            {
                field.flag_ref = ref;
            }
            else if constexpr (std::is_same_v<Value, unsigned int>)
            {
                field.count_ref = ref;
            }
            else if constexpr (std::is_same_v<Value, float>)
            {
                field.number_ref = ref;
            }
            else
            {
                field.text_ref = ref;
            }
            return field;
        }
    } // namespace

    settings_entry settings_section::add_flag(std::string key, bool& value)
    {
        return add(make_field(std::move(key), core::settings_value_kind::flag, value));
    }

    settings_entry settings_section::add_count(std::string key, unsigned int& value, unsigned int min, unsigned int max)
    {
        core::settings_field field = make_field(std::move(key), core::settings_value_kind::count, value);
        field.count_min = min;
        field.count_max = max;
        return add(std::move(field));
    }

    settings_entry settings_section::add_number(std::string key, float& value, float min, float max)
    {
        core::settings_field field = make_field(std::move(key), core::settings_value_kind::number, value);
        field.number_min = min;
        field.number_max = max;
        return add(std::move(field));
    }

    settings_entry settings_section::add_text(std::string key, std::string& value)
    {
        return add(make_field(std::move(key), core::settings_value_kind::text, value));
    }

    settings_entry settings_section::add(core::settings_field field)
    {
        if (field.key.empty() || std::any_of(m_fields.begin(),
                                             m_fields.end(),
                                             [&field](const std::unique_ptr<core::settings_field>& other)
                                             { return other->key == field.key; }))
        {
            m_errors.push_back("the section " + m_name + " has the key '" + field.key + "' twice, or an empty one");
        }
        m_fields.push_back(std::make_unique<core::settings_field>(std::move(field)));
        return settings_entry{*this, m_fields.size() - 1};
    }

    bool settings_section::register_with(core::settings_registry& registry, std::vector<std::string>& errors) const
    {
        const std::size_t errors_before = errors.size();
        errors.insert(errors.end(), m_errors.begin(), m_errors.end());
        for (const auto& section : registry.sections())
        {
            if (section->name == m_name)
            {
                errors.push_back("the settings section " + m_name + " is the name of a section registered already");
            }
        }
        for (const std::unique_ptr<core::settings_field>& field : m_fields)
        {
            if (std::string clash; clashes(registry, *field, clash))
            {
                errors.push_back(m_name + "." + field->key + " has " + clash);
            }
        }
        if (errors.size() != errors_before)
        {
            return false;
        }

        // The fields' closures reach their values directly; the instance is
        // only a non-null stand-in, which the registry's messages read as a
        // value they can name.
        core::settings_section& section = registry.add_section(m_name, const_cast<settings_section*>(this));
        for (const std::unique_ptr<core::settings_field>& field : m_fields)
        {
            core::settings_field registered = *field;
            // The help line, laid out as the engine's: the flag, its value,
            // then the description from the column they share.
            registered.help_line.clear();
            if (registered.cli_flag.has_value())
            {
                std::string line = "  " + *registered.cli_flag;
                if (registered.kind != core::settings_value_kind::flag)
                {
                    line += " <value>";
                }
                if (!field->help_line.empty())
                {
                    line += line.size() + 1 > k_help_column ? "\n" + std::string(k_help_column, ' ')
                                                            : std::string(k_help_column - line.size(), ' ');
                    line += field->help_line;
                }
                registered.help_line = line + "\n";
            }
            section.add_field(std::move(registered));
        }
        std::vector<const core::settings_field*> fields;
        fields.reserve(m_fields.size());
        for (const std::unique_ptr<core::settings_field>& field : m_fields)
        {
            fields.push_back(field.get());
        }
        section.log_resolved = [name = m_name, fields](const void*)
        {
            std::string text;
            for (const core::settings_field* field : fields)
            {
                text += (text.empty() ? "" : ", ") + field->key + "=" + value_text(*field);
            }
            LOG_INF("Settings %s: %s", name.c_str(), text.c_str());
        };
        return true;
    }

    std::string settings_section::help_lines() const
    {
        core::settings_registry scratch;
        std::vector<std::string> ignored;
        if (!register_with(scratch, ignored))
        {
            return {};
        }
        return scratch.help_lines_for(m_name);
    }

    game_settings::game_settings(std::vector<std::string> reserved) : m_reserved{std::move(reserved)} {}

    game_settings::~game_settings() = default;

    settings_section& game_settings::add(std::string name)
    {
        if (m_sealed)
        {
            throw std::logic_error{"the settings section " + name +
                                   " is added once the settings are resolved; add it before application::run, from "
                                   "app::register_modules or a plugin's registration function"};
        }
        bool refused = false;
        if (std::find(m_reserved.begin(), m_reserved.end(), name) != m_reserved.end())
        {
            m_errors.push_back("the game's settings section " + name + " has the name of the engine's section " + name);
            refused = true;
        }
        else if (std::any_of(m_sections.begin(),
                             m_sections.end(),
                             [&name](const std::unique_ptr<settings_section>& section)
                             { return section->name() == name; }))
        {
            m_errors.push_back("the game's settings section " + name + " is added twice");
            refused = true;
        }
        else if (name.empty())
        {
            m_errors.push_back("a game's settings section has no name");
            refused = true;
        }
        m_sections.push_back(std::make_unique<settings_section>(std::move(name)));
        if (refused)
        {
            m_refused.push_back(m_sections.back().get());
        }
        return *m_sections.back();
    }

    bool game_settings::register_with(core::settings_registry& registry)
    {
        for (const std::unique_ptr<settings_section>& section : m_sections)
        {
            if (std::find(m_refused.begin(), m_refused.end(), section.get()) == m_refused.end())
            {
                section->register_with(registry, m_errors);
            }
        }
        return m_errors.empty();
    }

    std::string game_settings::help_lines() const
    {
        std::string text;
        for (const std::unique_ptr<settings_section>& section : m_sections)
        {
            text += section->help_lines();
        }
        return text;
    }
} // namespace app
