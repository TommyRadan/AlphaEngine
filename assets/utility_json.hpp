// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file utility_json.hpp
 * @brief Reads an option's @c "utility" object (assets/utility.hpp) out of
 *        the JSON of the file that carries it: a behaviour tree, a state
 *        tree or a utility asset.
 */

#pragma once

#include <string>
#include <string_view>

#include <nlohmann/json_fwd.hpp>

#include <assets/utility.hpp>

namespace assets
{
    /**
     * @brief Reads @p json, an option's @c "utility" object, into @p out;
     *        false with @p error set on an error. @p where names it in the
     *        messages and @p label the file in the warnings logged.
     */
    bool read_utility_option(const nlohmann::json& json,
                             const std::string& where,
                             std::string_view label,
                             utility_option& out,
                             std::string& error);
} // namespace assets
