// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hlod_inclusion.hpp
 * @brief Whether a mesh goes into its world cell's HLOD (assets/hlod_build.hpp):
 *        the mesh component's @c hlod field.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <core/export.hpp>

namespace assets
{
    /**
     * @brief Whether a mesh goes into its cell's HLOD, as a scene file names
     *        it in the mesh component's @c hlod field: @c "auto",
     *        @c "include" or @c "exclude".
     */
    enum class hlod_inclusion : std::uint8_t
    {
        automatic, ///< when it is still and opaque (assets/hlod_build.hpp, @c collect_hlod_inputs)
        include,   ///< whatever moves it or its material's transparency
        exclude,   ///< never
    };

    /** @brief The name of @p inclusion as a scene file writes it. */
    ALPHA_API std::string_view to_string(hlod_inclusion inclusion) noexcept;

    /** @brief The inclusion named @p name; @c std::nullopt for none. */
    ALPHA_API std::optional<hlod_inclusion> parse_hlod_inclusion(std::string_view name) noexcept;
} // namespace assets
