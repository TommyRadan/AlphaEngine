// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file localization_bindings.cpp
 * @brief The @c localization table: the game's text by key in the current
 *        locale, and the locale itself (runtime/scripting/lua_behavior.hpp
 *        lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <string>
#include <vector>

#include <runtime/engine_services.hpp>
#include <runtime/localization.hpp>

namespace
{
    using runtime::scripting::raise;

    // The engine's localization; an error when the host has none.
    runtime::localization& strings_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->localization == nullptr)
        {
            raise("there is no localization to look text up in");
        }
        return *host.services->localization;
    }
} // namespace

void runtime::scripting::bind_localization(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table table = host.lua.create_named_table("localization");
    // localization.text(key): the key's text in the current locale, or the default locale's; the key itself when
    // neither has it.
    table["text"] = [owner](const std::string& key) { return strings_of(*owner).text(key); };
    // localization.has(key): whether the current locale, or the default locale, has the key's text.
    table["has"] = [owner](const std::string& key) { return strings_of(*owner).find(key).has_value(); };
    // localization.locale(): the locale shown, normalised ("pt-br").
    table["locale"] = [owner]() { return strings_of(*owner).locale(); };
    // localization.default_locale(): the locale whose text stands in for a key the shown one lacks.
    table["default_locale"] = [owner]() { return strings_of(*owner).default_locale(); };
    // localization.locales(): the locales the game's string tables hold, in order.
    table["locales"] = [owner](sol::this_state state)
    {
        const std::vector<std::string> locales = strings_of(*owner).locales();
        sol::state_view lua{state};
        sol::table out = lua.create_table(static_cast<int>(locales.size()), 0);
        for (std::size_t index = 0; index < locales.size(); ++index)
        {
            out[index + 1] = locales[index];
        }
        return out;
    };
    // localization.set_locale(tag): shows another locale; every label with a text_key follows, then
    // "locale_changed" is emitted. Raises an error for a tag that is no locale.
    table["set_locale"] = [owner](const std::string& locale)
    {
        if (!strings_of(*owner).set_locale(locale))
        {
            raise("'" + locale + "' is not a locale");
        }
    };
}
