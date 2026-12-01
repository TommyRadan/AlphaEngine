// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file play_session.hpp
 * @brief @ref editor::play_session, the editor's play mode: the edited
 *        scenes run as copies, and stopping goes back to them as they were.
 *
 * Device-free and ImGui-free: the unit tests start and stop sessions on
 * scenes with no engine.
 */

#pragma once

#include <cstddef>
#include <vector>

#include <core/math/trs.hpp>
#include <core/string_id.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct scene;
    struct scene_manager;
} // namespace runtime

namespace editor
{
    /**
     * @brief One run of the edited scenes in play mode.
     *
     * @ref start snapshots each edited scene with the scene serializer
     * (@c runtime::save_scene), disables it, and loads the snapshot as a
     * scene of its own (named after it, with @ref copy_suffix), which is
     * what plays: the copy is a separate instance of the scene, so nothing
     * done while playing reaches the edited scene. The copy of the active
     * scene becomes the active scene. @ref stop unloads the copies and
     * enables the edited scenes again, as they were, with the active scene
     * as it was.
     *
     * The persistent scene is not a scene file: the game modules build
     * what it holds in code, which the serializer may not be able to copy,
     * so it plays in place. @ref start records the pose and active flag of
     * each of its nodes, and @ref stop puts them back and destroys the
     * nodes created in it since; a node destroyed in it while playing is
     * gone, and its components' own state (a body's velocity, a script's
     * variables) is not restored.
     */
    class play_session
    {
    public:
        /** @brief Appended to an edited scene's name for its copy. */
        static constexpr const char* copy_suffix = " (playing)";

        /**
         * @brief Starts playing every scene of @p scenes but the persistent
         *        one and @p editor_scene (the editor's own, which neither
         *        plays nor is copied); false when already playing.
         */
        bool start(runtime::scene_manager& scenes, const runtime::scene* editor_scene);

        /** @brief Stops playing and goes back to the edited scenes; false when not playing. */
        bool stop(runtime::scene_manager& scenes);

        bool playing() const noexcept
        {
            return m_playing;
        }

        /** @brief The copy that plays in place of @p edited, or @c nullptr. */
        runtime::scene* copy_of(runtime::scene_manager& scenes, const runtime::scene& edited) const;

        /** @brief True for a copy this session made. */
        bool is_copy(runtime::scene_manager& scenes, const runtime::scene& scene) const;

    private:
        struct played_scene
        {
            runtime::scene* edited{nullptr};
            core::string_id copy;
        };

        struct persistent_node
        {
            runtime::node_handle node;
            core::math::trs pose;
            bool active{true};
        };

        bool m_playing{false};
        std::vector<played_scene> m_scenes;
        std::vector<persistent_node> m_persistent;
        runtime::scene* m_active{nullptr};
    };
} // namespace editor
