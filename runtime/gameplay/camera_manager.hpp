// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file camera_manager.hpp
 * @brief The view the game is seen through: a camera node it follows, and
 *        an eased blend from one camera node to another over time.
 *
 * The camera manager does not move the scene's cameras: it owns a camera of
 * its own, the output camera, on a node it makes in the persistent scene
 * (@ref camera_manager::output_camera), which outranks every other camera
 * for the main view (@ref camera_manager::priority) while the manager has a
 * view target, and stands down, disabled, while it has none, so the scene's
 * own cameras arbitrate as they would without it. Each frame, once every
 * world matrix has settled, the manager places the output camera at its
 * view target's view (@ref view_of): the target's camera, composed with its
 * offset, and that camera's lens, or the node itself through the lens the
 * output camera has. During a blend it places it between the view it
 * blends from and the target's, eased by the blend's curve
 * (@ref blend_views): positions and lenses linearly, rotations along the
 * shortest arc. A blend from a target that still exists follows that
 * target as it moves; a blend begun while another runs, or from a target
 * that is gone, starts from the view the output camera last had. A blend
 * of zero seconds is a cut (@c camera_component::cut), so the image
 * reprojects nothing from the view before it.
 *
 * Blends advance on game time, so they hold while the game is paused.
 * Main-thread-only, as the scenes are.
 */

#pragma once

#include <optional>

#include <core/export.hpp>
#include <core/math/easing.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
    struct scene;
} // namespace runtime

namespace runtime::gameplay
{
    /** @brief Where a camera looks from, which way, and through what lens. */
    struct camera_view
    {
        /** @brief The eye, in world space. */
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        /** @brief The orientation: the camera looks along its rotated +X with its rotated +Z up. */
        core::math::quat rotation{};
        /** @brief The vertical field of view, in radians. */
        float field_of_view{1.2217305f};
        /** @brief The near clip distance, in metres. */
        float near_clip{0.1f};
        /** @brief The far clip distance, in metres. */
        float far_clip{1000.0f};
        /** @brief Whether the view has no far plane, whatever @ref far_clip is. */
        bool infinite_far{false};
    };

    /**
     * @brief The view through @p target: its camera component's world pose
     *        (the node's composed with the camera's offset) and, for a
     *        perspective camera, its lens; the node's own world pose and
     *        @p lens's lens for a node without one.
     *
     * The pose's scale is dropped: the rotation is that of the matrix's
     * normalised axes.
     */
    ALPHA_API camera_view view_of(node& target, const camera_view& lens = {});

    /**
     * @brief The view @p alpha of the way from @p from to @p to: the
     *        position and the lens linearly, the rotation along the
     *        shortest arc. @p alpha is clamped to [0, 1].
     */
    ALPHA_API camera_view blend_views(const camera_view& from, const camera_view& to, float alpha) noexcept;

    /** @brief How a change of view target is made (see @ref camera_manager::set_view_target). */
    struct blend_settings
    {
        /** @brief How long the blend takes, in seconds of game time; 0 (or less) cuts at once. */
        float seconds{0.0f};
        /** @brief How the blend eases from one view to the other (core/math/easing.hpp). */
        core::math::easing curve{core::math::easing::in_out_cubic};
    };

    /** @brief See the file notes. */
    class ALPHA_API camera_manager
    {
    public:
        /** @brief The priority the output camera has unless @ref set_priority sets another. */
        static constexpr int default_priority = 1000;

        camera_manager() = default;
        ~camera_manager() = default;
        camera_manager(const camera_manager&) = delete;
        camera_manager& operator=(const camera_manager&) = delete;
        camera_manager(camera_manager&&) = delete;
        camera_manager& operator=(camera_manager&&) = delete;

        /**
         * @brief Makes @p target the node the game is seen through, blending
         *        to it as @p blend says; @c nullptr lets go of the view, so
         *        the scene's cameras arbitrate again.
         *
         * Setting the target it has already does nothing. Takes effect at
         * the next @ref update, so it may be called from any hook.
         */
        void set_view_target(node* target, const blend_settings& blend = {});

        /** @brief The node the game is seen through, or @c nullptr for none (or one since destroyed). */
        node* view_target() const noexcept;

        /** @brief Whether a blend to the view target is under way. */
        bool blending() const noexcept;

        /**
         * @brief How far the blend has run, as a share of its time in
         *        [0, 1], before its curve eases it; 1 when no blend runs.
         */
        float blend_progress() const noexcept;

        /** @brief The share of the way the view stands from the blend's start to its target, eased by its curve. */
        float blend_alpha() const noexcept;

        /** @brief The view the output camera was last given, or none before the first view target. */
        const std::optional<camera_view>& view() const noexcept
        {
            return m_view;
        }

        /**
         * @brief Advances the blend by @p seconds of game time and places the
         *        output camera, making it in @p output_scene the first time
         *        a target is set. Run once per frame, after the world matrices
         *        have settled and outside any scene walk; the engine runs it
         *        in the @c transform_propagation stage.
         *
         * A view target destroyed meanwhile lets go of the view, as
         * @c set_view_target(nullptr) does.
         */
        void update(double seconds, scene& output_scene);

        /** @brief The node of the output camera, or @c nullptr before the first update with a target. */
        node* output_camera() const noexcept;

        /** @brief The output camera's priority among the main view's cameras (@c camera::set_priority). */
        int priority() const noexcept
        {
            return m_priority;
        }

        /** @brief Sets the output camera's priority, from the next update. */
        void set_priority(int priority) noexcept
        {
            m_priority = priority;
        }

        /**
         * @brief Forgets the view target, the blend and the output camera
         *        (destroying its node when it still exists), as it was
         *        before the first target. For the engine's quit.
         */
        void reset();

    private:
        node_handle m_target;
        // The target set since the last update, applied there.
        std::optional<node_handle> m_pending_target;
        blend_settings m_pending_blend;

        // The blend: the node it blends from while that node still exists,
        // else the view it started from; its length, curve and time run.
        node_handle m_from;
        camera_view m_from_view;
        float m_blend_seconds{0.0f};
        float m_blend_elapsed{0.0f};
        core::math::easing m_curve{core::math::easing::in_out_cubic};
        bool m_blending{false};
        bool m_cut{false};

        std::optional<camera_view> m_view;
        node_handle m_output;
        int m_priority{default_priority};
    };
} // namespace runtime::gameplay
