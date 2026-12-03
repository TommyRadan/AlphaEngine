// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file deprecated.hpp
 * @brief @c ALPHA_DEPRECATED(msg), which marks a part of the public API that is on its way out.
 *
 * It lives in core, the module every other one builds on, so that an
 * engine header the public API reaches can mark one of its own
 * declarations as well as an @c <alpha/...> header can; game code reaches
 * it through alpha/deprecated.hpp. The removal policy is in app/CLAUDE.md.
 */

#pragma once

/**
 * @brief Marks a declaration of the public API as deprecated: code that uses it compiles with a warning that shows
 *        @p msg, which names what to use instead.
 *
 * It expands to @c [[deprecated(msg)]] and goes where that attribute
 * goes: before a function or a variable, after @c struct / @c class or an
 * alias's name.
 *
 * @code
 * ALPHA_DEPRECATED("use node::find_child") node* child_named(std::string_view name);
 * struct ALPHA_DEPRECATED("use alpha::spot_light") cone_light;
 * using old_name ALPHA_DEPRECATED("use alpha::new_name") = new_name;
 * @endcode
 *
 * A game that is not ready to move off a deprecated part yet defines
 * @c ALPHA_NO_DEPRECATION_WARNINGS before its first include of the API,
 * and the macro expands to nothing.
 */
#if defined(ALPHA_NO_DEPRECATION_WARNINGS)
#define ALPHA_DEPRECATED(msg)
#else
#define ALPHA_DEPRECATED(msg) [[deprecated(msg)]]
#endif
