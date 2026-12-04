// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_material.hpp
 * @brief Physics material assets: how a collider's surface rubs and
 *        bounces, as plain data read from a @c .physmat.json file.
 *
 * A physics material file is a JSON object:
 * @code
 * {
 *     "friction": 0.02,
 *     "restitution": 0.0,
 *     "friction_combine": "minimum",
 *     "restitution_combine": "maximum"
 * }
 * @endcode
 * Every key is optional and takes the value of a default
 * @ref physics_material when it is left out. @c friction is a Coulomb
 * friction coefficient, 0 or more (typically 0 to 1); @c restitution is the
 * bounciness, 0 (none) to 1 (fully elastic). The two @c *_combine keys name
 * how the value meets the other collider's in a contact
 * (@ref physics_combine): @c "average", @c "geometric_mean", @c "minimum",
 * @c "multiply" or @c "maximum". A key the format does not list is a
 * warning, a value of the wrong kind or out of range an error.
 *
 * The asset database claims the file by its @c .physmat.json extension
 * (the @c physics_material importer, assets/asset_database.hpp), and the
 * cook step checks it with @ref parse_physics_material and copies it as it
 * is (assets/cook.hpp). Built with the engine's physics only
 * (@c ALPHA_WITH_PHYSICS).
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace assets
{
    /**
     * @brief How the friction or the restitution of two touching colliders
     *        combine into the contact's.
     *
     * When the two colliders name different modes, the one listed later
     * here wins: @c maximum over @c multiply over @c minimum over
     * @c geometric_mean over @c average.
     */
    enum class physics_combine
    {
        /** @brief (a + b) / 2. */
        average,
        /** @brief sqrt(a * b). */
        geometric_mean,
        /** @brief The smaller of the two. */
        minimum,
        /** @brief a * b. */
        multiply,
        /** @brief The larger of the two. */
        maximum,
    };

    /**
     * @brief A physics material: a surface's friction and restitution and
     *        how each combines with the other surface's in a contact.
     *
     * The defaults are those of a collider that names no material: friction
     * combined as the geometric mean and restitution as the maximum.
     */
    struct physics_material
    {
        /** @brief Coulomb friction coefficient, 0 or more (typically 0 to 1). */
        float friction{0.5f};
        /** @brief Bounciness, 0 (none) to 1 (fully elastic). */
        float restitution{0.0f};
        physics_combine friction_combine{physics_combine::geometric_mean};
        physics_combine restitution_combine{physics_combine::maximum};

        bool operator==(const physics_material&) const = default;
    };

    /** @brief The name a material file gives @p mode (@c "geometric_mean", ...). */
    ALPHA_API std::string_view physics_combine_name(physics_combine mode) noexcept;

    /** @brief The mode a material file names @p name, or @c std::nullopt for no mode. */
    ALPHA_API std::optional<physics_combine> physics_combine_from_name(std::string_view name) noexcept;

    /**
     * @brief Combines @p a, whose surface asks for @p a_mode, with @p b,
     *        whose surface asks for @p b_mode: by whichever of the two modes
     *        wins (see @ref physics_combine).
     */
    ALPHA_API float combine_physics_values(physics_combine a_mode, float a, physics_combine b_mode, float b) noexcept;

    /**
     * @brief The material the text of a material file describes (see the
     *        file comment), or @c std::nullopt, with the reason in
     *        @p error when it is given, for text that is not one.
     * @param label Names the file in the warnings about unknown keys.
     */
    ALPHA_API std::optional<physics_material>
    parse_physics_material(std::string_view text, std::string_view label = {}, std::string* error = nullptr);
} // namespace assets
