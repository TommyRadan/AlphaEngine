// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file model_animation.hpp
 * @brief What a model's meta asks of its animations: the events each one
 *        fires (footsteps, hits), read from the meta's @c animation
 *        object.
 *
 * The events of a model's animations are authored in its meta, under its
 * @c settings, keyed by the animation's name:
 * @code{.json}
 * "settings": {
 *   "animation": {
 *     "events": {
 *       "walk": [ { "time": 0.0, "name": "footstep", "data": "left" },
 *                 { "time": 0.4, "name": "footstep", "data": "right" } ]
 *     }
 *   }
 * }
 * @endcode
 * Each event has a @c time in seconds from the animation's start (0 or
 * more), a @c name and, optionally, a @c data string its listeners read.
 * A tools build's loose import gives the document its meta's events
 * (@ref apply_animation_events); the cook writes them into the cooked model,
 * which a cooked build reads them back from.
 */

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include <assets/gltf_importer.hpp>

namespace assets
{
    /** @brief What a model's meta asks of its animations. */
    struct model_animation_settings
    {
        /** @brief The events of each animation, by its name, in the order the meta lists them. */
        std::map<std::string, std::vector<gltf_animation_event>, std::less<>> events;
    };

    /**
     * @brief The animation settings of a model's import @p settings (its
     *        meta's @c settings object; none without an @c animation object),
     *        or @c std::nullopt with the reason in @p error when they are
     *        malformed: an @c animation or @c events that is not an object,
     *        an animation's events that are not an array, or an event without
     *        a @c name string, with a @c time that is not a number of 0 or
     *        more, or a @c data that is not a string.
     */
    std::optional<model_animation_settings> read_model_animation_settings(const nlohmann::json& settings,
                                                                          std::string& error);

    /**
     * @brief Gives each animation of @p document the events @p settings
     *        lists under its name, sorted by time; an animation the settings
     *        do not name keeps its own. Returns the names the settings list
     *        that no animation of the document carries, for the caller to
     *        warn about.
     */
    std::vector<std::string> apply_animation_events(gltf_document& document, const model_animation_settings& settings);
} // namespace assets
