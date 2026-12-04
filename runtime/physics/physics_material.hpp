// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_material.hpp
 * @brief The physics materials colliders name: a surface's friction and
 *        restitution and how they combine with another surface's.
 *
 * A material is loaded from a @c .physmat.json asset
 * (assets/physics_material.hpp has the format) with @ref load_material, or
 * made in code with @ref make_material, and shared by every collider that
 * names it (@ref collider_settings::material). In a contact, the two
 * bodies' frictions combine by the mode that wins of the two each one's
 * material names, and their restitutions the same way
 * (@c assets::combine_physics_values). A body whose collider names no
 * material has its rigidbody's friction and restitution and names the
 * other body's modes, so it meets a material by the material's modes and
 * another body with no material by the default ones: the geometric mean
 * for friction and the maximum for restitution.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include <assets/physics_material.hpp>
#include <core/export.hpp>

namespace runtime::physics
{
    /** @brief How two surfaces' friction or restitution combine (see @c assets::physics_combine). */
    using combine_mode = assets::physics_combine;

    /** @brief A physics material, shared by the colliders that name it. Immutable once made. */
    struct physics_material
    {
        /**
         * @brief The VFS canonical key of the file it was loaded from
         *        (@c core::vfs::canonical_key), or empty for one made in code,
         *        which a scene file cannot name.
         */
        std::string key;
        assets::physics_material settings;
    };

    /** @brief A material made in code, with no file behind it. */
    inline std::shared_ptr<const physics_material> make_material(const assets::physics_material& settings)
    {
        return std::make_shared<const physics_material>(physics_material{{}, settings});
    }

    /**
     * @brief The material the asset at @p path describes, read through the
     *        process VFS, or @c nullptr, with a warning, when it cannot be
     *        read or is not one.
     *
     * Loads of the same file share one material while any collider holds
     * it; a load after the last one went reads the file again.
     * Main-thread-only.
     */
    ALPHA_API std::shared_ptr<const physics_material> load_material(const std::filesystem::path& path);
} // namespace runtime::physics
