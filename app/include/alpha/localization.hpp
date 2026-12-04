// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file localization.hpp
 * @brief The game's text in every locale its string tables hold, looked up by key in the locale shown, and the
 * change of locale UI labels follow.
 *
 * The engine's @c alpha::localization is @c engine_services::localization (alpha/scene.hpp): @c text(key) is a
 * key's text in the current locale, falling back to the default locale and then to the key itself;
 * @c set_locale(tag) shows another locale, every label whose @c ui_element_component names a text key
 * (@c set_text_key, then @c alpha::apply_text_key) follows, and @c alpha::locale_changed is emitted on the event
 * bus. A string table is a @c .strings.json file of the game's content (@c alpha::string_table).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <assets/string_table.hpp>
#include <runtime/localization.hpp>

namespace alpha
{
    using assets::normalize_locale;
    using assets::string_table;
    using runtime::apply_text_key;
    using runtime::locale_changed;
    using runtime::localization;
} // namespace alpha
