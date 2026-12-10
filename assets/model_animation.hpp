// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file model_animation.hpp
 * @brief What a model's meta asks of its animations: the events each one
 *        fires (footsteps, hits), how the cook compresses them and which of
 *        its nodes are the bones of the humanoid rig, read from the meta's
 *        @c animation object.
 *
 * The events of a model's animations are authored in its meta, under its
 * @c settings, keyed by the animation's name:
 * @code{.json}
 * "settings": {
 *   "animation": {
 *     "events": {
 *       "walk": [ { "time": 0.0, "name": "footstep", "data": "left" },
 *                 { "time": 0.4, "name": "footstep", "data": "right" } ]
 *     },
 *     "compression": { "max_error": 0.0001, "shell_distance": 0.03 },
 *     "humanoid": { "hips": "pelvis", "left_foot": "ankle.L", "right_foot": "ankle.R" },
 *     "face": { "shapes": { "jawOpen": "Mouth_Open" }, "jaw": { "joint": "jaw" } }
 *   }
 * }
 * @endcode
 * Each event has a @c time in seconds from the animation's start (0 or
 * more), a @c name and, optionally, a @c data string its listeners read.
 * A tools build's loose import gives the document its meta's events
 * (@ref apply_animation_events); the cook writes them into the cooked model,
 * which a cooked build reads them back from.
 *
 * The cook compresses a model's animations within an error bound
 * (assets/animation_compression.hpp). @c compression is @c false to store
 * them as they are, or an object whose @c max_error and @c shell_distance
 * (both in metres, more than 0) replace the defaults; without it the cook
 * compresses with the defaults.
 *
 * @c humanoid maps bones of the humanoid rig (assets/humanoid_rig.hpp), by
 * their names, to the model's nodes, by theirs: what retargeting plays
 * another model's clips on this one through. The import resolves the names
 * to the document's nodes (@ref apply_humanoid_rig), and the cooked model
 * carries them.
 *
 * @c face maps the shapes of the face rig (assets/face_rig.hpp) to the
 * model's morph targets and its jaw and eyes to its nodes, which the import
 * gives the document (@ref apply_face_rig) and the cooked model carries.
 */

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include <assets/animation_compression.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>

namespace assets
{
    /** @brief What a model's meta asks of its animations. */
    struct model_animation_settings
    {
        /** @brief The events of each animation, by its name, in the order the meta lists them. */
        std::map<std::string, std::vector<gltf_animation_event>, std::less<>> events;

        /** @brief How the cook compresses the model's animations. */
        animation_compression_settings compression;

        /**
         * @brief The node each humanoid bone the meta maps is, by the node's
         *        name, in the rig's bone order; empty when the meta maps none.
         */
        std::vector<std::pair<humanoid_bone, std::string>> humanoid;

        /** @brief The face rig the meta maps (assets/face_rig.hpp); not @c present without a @c face object. */
        face_map face;
    };

    /**
     * @brief The animation settings of a model's import @p settings (its
     *        meta's @c settings object; none without an @c animation object),
     *        or @c std::nullopt with the reason in @p error when they are
     *        malformed: an @c animation or @c events that is not an object,
     *        an animation's events that are not an array, or an event without
     *        a @c name string, with a @c time that is not a number of 0 or
     *        more, or a @c data that is not a string, or a @c compression
     *        that is neither @c false nor an object, or whose @c max_error or
     *        @c shell_distance is not a number more than 0, or a
     *        @c humanoid that is not an object, names a bone the humanoid rig
     *        does not have, maps a bone to anything but a node's name, or
     *        maps two bones to one node, or a @c face that is not an object,
     *        whose @c shapes is not an object, names a shape the face rig
     *        does not have or maps one to anything but a target's name, or
     *        whose @c jaw, @c left_eye or @c right_eye is not an object with
     *        a @c joint name, axes of three numbers with a length and a
     *        numeric @c angle.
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

    /**
     * @brief Gives @p document the humanoid rig @p settings maps: each bone
     *        the node of its name (the first node of the name), in
     *        @c gltf_document::humanoid; leaves the document's rig alone when
     *        the settings map no bone. Returns the node names the settings
     *        use that no node of the document carries, for the caller to
     *        warn about (their bones are left out).
     */
    std::vector<std::string> apply_humanoid_rig(gltf_document& document, const model_animation_settings& settings);

    /**
     * @brief Gives @p document the face rig @p settings maps, in
     *        @c gltf_document::face; leaves the document's face alone when the
     *        settings have none. Returns the joint names the face uses that no
     *        node of the document carries, for the caller to warn about (their
     *        joints are left out).
     */
    std::vector<std::string> apply_face_rig(gltf_document& document, const model_animation_settings& settings);
} // namespace assets
