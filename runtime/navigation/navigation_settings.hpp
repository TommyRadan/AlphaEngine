// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navigation_settings.hpp
 * @brief The @c navigation settings section: the flags a navigation mesh's
 *        polygons carry, the areas of ground a level marks and what each
 *        costs to cross, and the agent types that get a mesh of their own.
 *
 * In @c settings.json, or a project's @c settings:
 * @code
 * "navigation": {
 *     "flags": ["door", "swim"],
 *     "areas": [
 *         {"name": "road", "cost": 0.5},
 *         {"name": "swamp", "cost": 5},
 *         {"name": "door", "flags": ["walk", "door"]}
 *     ],
 *     "agent_types": [
 *         {"name": "dog", "radius": 0.25, "height": 0.6, "exclude": ["door"]}
 *     ]
 * }
 * @endcode
 * @c flags names the flags after @c walk, which is always the first, up to
 * 16 in all. Each entry of @c areas is an area a @c nav_area or a
 * @c nav_link names, given the ids 1 up in order (so add an area at the end
 * to keep a baked mesh's): its @c cost, the factor its polygons' length is
 * multiplied by when a path crosses them (1 by default; the ground no area
 * marks is the area @c default, of cost 1), and the @c flags its polygons
 * carry (@c walk by default). Each entry of @c agent_types is a kind of
 * agent the navigation builds a mesh of its own for, from the scene's
 * @c navmesh component's settings with the sizes it gives (@c radius,
 * @c height, @c max_climb, @c max_slope), whose queries and agents leave
 * out the polygons with any flag it @c exclude s and keep only those with a
 * flag it @c include s (every flag when it names none). A later settings
 * layer replaces each key whole. The engine hands the result to its
 * navigation world as it comes up (@c world::set_areas,
 * @c world::set_agent_types).
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/navmesh_build.hpp>
#include <core/export.hpp>

namespace core
{
    class settings_registry;
}

namespace runtime::navigation
{
    /** @brief An area as @c navigation.areas names it. */
    struct area_type
    {
        std::string name;
        /** @brief What crossing it costs, per metre, against the default ground's 1. */
        float cost{1.0f};
        /** @brief The flags its polygons carry; empty for @c walk alone. */
        std::vector<std::string> flags;
    };

    /** @brief An agent type as @c navigation.agent_types names it; a size it leaves out is the mesh component's. */
    struct agent_type
    {
        std::string name;
        std::optional<float> radius;
        std::optional<float> height;
        std::optional<float> max_climb;
        std::optional<float> max_slope;
        /** @brief The flags of which its paths keep only polygons with one; empty for every flag. */
        std::vector<std::string> include;
        /** @brief The flags whose polygons its paths leave out. */
        std::vector<std::string> exclude;
    };

    /** @brief The @c navigation section as the settings layers give it (see the file comment). */
    struct navigation_settings
    {
        /** @brief @c navigation.flags: the flags named after @c walk. */
        std::vector<std::string> flags;
        /** @brief @c navigation.areas, in order. */
        std::vector<area_type> areas;
        /** @brief @c navigation.agent_types, in order. */
        std::vector<agent_type> agent_types;
    };

    /**
     * @brief The areas and flags a navigation world builds and queries with:
     *        each area's id, cost and flags, and each flag's bit.
     */
    struct ALPHA_API area_table
    {
        /** @brief The name of each flag by its bit, @c walk first. */
        std::vector<std::string> flag_names{"walk"};
        /** @brief The name of each named area, area id 1 first. */
        std::vector<std::string> area_names;
        /** @brief What crossing each area costs, by area id. */
        std::array<float, assets::navmesh::area_count> costs{};
        /** @brief The flags each area's polygons carry, by area id. */
        std::array<std::uint16_t, assets::navmesh::area_count> flags = assets::navmesh::default_area_flags();

        area_table();

        /** @brief The id of the area named @p name: @c default (or an empty name) is @c default_area; @c std::nullopt
         * for none. */
        std::optional<std::uint8_t> find_area(std::string_view name) const;

        /** @brief The bit of the flag named @p name, or @c std::nullopt. */
        std::optional<std::uint16_t> find_flag(std::string_view name) const;

        /** @brief The bits of the flags @p names names, the names of none added to @p unknown when it is given. */
        std::uint16_t flags_of(const std::vector<std::string>& names,
                               std::vector<std::string>* unknown = nullptr) const;
    };

    /** @brief Registers the @c navigation section against @p registry, read into @p out. */
    ALPHA_API void register_settings(core::settings_registry& registry, navigation_settings& out);

    /**
     * @brief The area table @p settings describe. A flag past the 16th, an
     *        area past the 62nd, a name given twice and a flag no entry of
     *        @c flags names are left out, each with a line added to
     *        @p problems when it is given.
     */
    ALPHA_API area_table resolve_areas(const navigation_settings& settings,
                                       std::vector<std::string>* problems = nullptr);
} // namespace runtime::navigation
