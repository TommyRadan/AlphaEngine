// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "localization"

#include <runtime/localization.hpp>

#include <cstddef>
#include <utility>

#include <assets/asset_database.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/ui/label.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    localization::localization() = default;

    void localization::add_table(const assets::string_table& table, std::string_view source)
    {
        auto& strings = m_tables[table.locale];
        for (const auto& [key, text] : table.strings)
        {
            if (!strings.emplace(key, text).second)
            {
                LOG_WRN("%.*s: the key '%s' is in another '%s' table already; keeping the first one's text",
                        static_cast<int>(source.size()),
                        source.data(),
                        key.c_str(),
                        table.locale.c_str());
            }
        }
        ++m_revision;
        apply_to_scenes();
    }

    void localization::apply_to_scenes() const
    {
        if (m_scenes != nullptr)
        {
            apply_text_keys(*m_scenes, *this);
        }
    }

    std::size_t localization::load(const assets::asset_database& database)
    {
        std::size_t added = 0;
        for (const assets::asset_record& record : database.records())
        {
            if (record.importer != "strings")
            {
                continue;
            }
            const std::string& file = record.cooked.empty() ? record.path : record.cooked;
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::default_vfs().read_file(core::os::utf8_path(file), bytes, &error))
            {
                LOG_ERR("string table %s could not be read: %s", record.path.c_str(), error.c_str());
                continue;
            }
            const std::optional<assets::string_table> table = assets::read_string_table(bytes, error);
            if (!table)
            {
                LOG_ERR("string table %s could not be read: %s", record.path.c_str(), error.c_str());
                continue;
            }
            add_table(*table, record.path);
            ++added;
        }
        if (added != 0)
        {
            const std::vector<std::string> held = locales();
            std::string listed;
            for (const std::string& locale : held)
            {
                listed += (listed.empty() ? "" : ", ") + locale;
            }
            LOG_INF("Read %zu string tables, for %s", added, listed.c_str());
        }
        return added;
    }

    void localization::clear()
    {
        m_tables.clear();
        m_reported_missing.clear();
        ++m_revision;
        apply_to_scenes();
    }

    bool localization::set_default_locale(std::string_view locale)
    {
        std::string normalized = assets::normalize_locale(locale);
        if (normalized.empty())
        {
            LOG_WRN("'%.*s' is not a locale; the default locale stays '%s'",
                    static_cast<int>(locale.size()),
                    locale.data(),
                    m_default_locale.c_str());
            return false;
        }
        if (normalized != m_default_locale)
        {
            m_default_locale = std::move(normalized);
            ++m_revision;
            apply_to_scenes();
        }
        return true;
    }

    bool localization::set_locale(std::string_view locale)
    {
        std::string normalized = locale.empty() ? m_default_locale : assets::normalize_locale(locale);
        if (normalized.empty())
        {
            LOG_WRN("'%.*s' is not a locale; the locale stays '%s'",
                    static_cast<int>(locale.size()),
                    locale.data(),
                    m_locale.c_str());
            return false;
        }
        if (normalized == m_locale)
        {
            return true;
        }
        if (!m_tables.empty() && !holds_locale(normalized))
        {
            LOG_WRN("no string table holds the locale '%s'; its text is the default locale's, '%s'",
                    normalized.c_str(),
                    m_default_locale.c_str());
        }
        std::string previous = std::exchange(m_locale, std::move(normalized));
        ++m_revision;
        LOG_INF("Locale: %s", m_locale.c_str());
        apply_to_scenes();
        if (m_events != nullptr)
        {
            m_events->emit<locale_changed>(m_locale, std::move(previous));
        }
        return true;
    }

    std::vector<std::string> localization::locales() const
    {
        std::vector<std::string> out;
        out.reserve(m_tables.size());
        for (const auto& [locale, strings] : m_tables)
        {
            out.push_back(locale);
        }
        return out;
    }

    bool localization::holds_locale(std::string_view locale) const
    {
        for (std::string at = assets::normalize_locale(locale); !at.empty(); at = assets::parent_locale(at))
        {
            if (m_tables.contains(at))
            {
                return true;
            }
        }
        return false;
    }

    bool localization::has(std::string_view key, std::string_view locale) const
    {
        const auto table = m_tables.find(assets::normalize_locale(locale));
        return table != m_tables.end() && table->second.contains(key);
    }

    const std::string* localization::lookup(std::string_view key, std::string_view locale) const
    {
        for (std::string at{locale}; !at.empty(); at = assets::parent_locale(at))
        {
            if (const auto table = m_tables.find(at); table != m_tables.end())
            {
                if (const auto found = table->second.find(key); found != table->second.end())
                {
                    return &found->second;
                }
            }
        }
        return nullptr;
    }

    std::optional<std::string> localization::find(std::string_view key) const
    {
        const std::string* found = lookup(key, m_locale);
        if (found == nullptr && m_default_locale != m_locale)
        {
            found = lookup(key, m_default_locale);
        }
        return found != nullptr ? std::optional<std::string>{*found} : std::nullopt;
    }

    std::string localization::text(std::string_view key) const
    {
        if (std::optional<std::string> found = find(key))
        {
            return std::move(*found);
        }
        std::string reported = m_locale + "\n" + std::string{key};
        if (m_reported_missing.insert(std::move(reported)).second)
        {
            LOG_WRN("no text for the key '%.*s' in the locale '%s' or the default locale '%s'; showing the key",
                    static_cast<int>(key.size()),
                    key.data(),
                    m_locale.c_str(),
                    m_default_locale.c_str());
        }
        return std::string{key};
    }

    void apply_text_key(ui_element_component& ui, const localization& strings)
    {
        if (ui.text_key().empty())
        {
            return;
        }
        if (auto* label = ui.get_as<rendering_engine::ui::label>())
        {
            label->set_text(strings.text(ui.text_key()));
        }
    }

    void apply_text_keys(scene_manager& scenes, const localization& strings)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each<ui_element_component>([&strings](node&, ui_element_component& ui)
                                                              { apply_text_key(ui, strings); });
        }
    }
} // namespace runtime
