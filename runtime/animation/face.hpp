// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file face.hpp
 * @brief A character's face: the expressions of a face asset
 *        (assets/face_asset.hpp) eased in and out by weight, blended into
 *        the weight of each shape of the face rig (assets/face_rig.hpp),
 *        which an animator adds over the morph-target weights its clips or
 *        graph give a mesh and turns its jaw and eyes by.
 */

#pragma once

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <assets/face_asset.hpp>
#include <assets/face_rig.hpp>
#include <core/export.hpp>
#include <core/math/quat.hpp>

namespace assets
{
    struct asset_database;
}

namespace runtime::animation
{
    /** @brief A weight for each shape of the face rig, in @c assets::face_shape order. */
    using face_shape_weights = std::array<float, assets::face_shape_count>;

    /**
     * @brief The face layer of one character: its expressions' weights,
     *        each easing towards the weight last asked of it over the time
     *        asked, at the fixed step, and read between the last two steps.
     *
     * The shapes' weights are the sum of each expression's weight times the
     * weight it gives the shape, held from 0 to 1. Device-free; the animator
     * owns one (runtime/components/animator_component.hpp).
     */
    class ALPHA_API face_state
    {
    public:
        /**
         * @brief Takes @p asset's expressions; an expression of the old
         *        asset that the new one has keeps its weight, the rest go.
         */
        void set_asset(std::shared_ptr<const assets::face_asset> asset);

        /** @brief The face asset whose expressions play; null without one. */
        const std::shared_ptr<const assets::face_asset>& asset() const noexcept
        {
            return m_asset;
        }

        /**
         * @brief Eases expression @p name to @p weight (held from 0 to 1)
         *        over @p seconds, smoothly from where it is (at once for 0 or
         *        less). False, and nothing changes, when the asset has no
         *        expression of that name.
         */
        bool set_expression(std::string_view name, float weight, float seconds);

        /** @brief Expression @p name's weight at the latest step; 0 for one the asset lacks. */
        float expression(std::string_view name) const noexcept;

        /** @brief Moves every expression on by @p seconds, keeping the weights before for @ref shapes. */
        void advance(float seconds);

        /** @brief Whether an expression is still easing, or eased in the latest step. */
        bool changing() const noexcept;

        /** @brief Whether any expression has a weight, at the latest step or the one before. */
        bool active() const noexcept;

        /**
         * @brief Writes each shape's weight @p alpha of the way between the
         *        step before the latest one and the latest into @p out.
         */
        void shapes(float alpha, face_shape_weights& out) const;

    private:
        struct channel
        {
            const assets::face_expression* expression{nullptr};
            float weight{0.0f};
            float previous{0.0f};
            float start{0.0f};
            float target{0.0f};
            float elapsed{0.0f};
            float duration{0.0f};
        };

        std::shared_ptr<const assets::face_asset> m_asset;
        std::vector<channel> m_channels;
        bool m_changed{false};
    };

    /**
     * @brief The turn a face joint makes from the pose under it for shapes'
     *        weights @p pitch (up) and @p yaw (towards the face's left):
     *        about the joint's axes by those weights times its angle.
     */
    ALPHA_API core::math::quat face_joint_turn(const assets::face_joint& joint, float pitch, float yaw) noexcept;

    /**
     * @brief Adds the face's shapes' weights @p shapes to a mesh's
     *        morph-target weights @p weights through @p targets, the mesh's
     *        resolution of the face rig, each held from 0 to 1 where a shape
     *        has weight. Returns whether any target changed.
     */
    ALPHA_API bool
    add_face_shapes(const face_shape_weights& shapes, const assets::face_targets& targets, std::vector<float>& weights);

    /**
     * @brief The face asset (a @c .face.json file, assets/face_asset.hpp)
     *        @p reference names: a GUID (32 hex digits) looked up in
     *        @p database, or else a path, read through the VFS. Null, with
     *        @p error saying why, when it cannot be found, read or parsed.
     */
    ALPHA_API std::shared_ptr<const assets::face_asset>
    load_face_asset(std::string_view reference, const assets::asset_database* database, std::string* error = nullptr);
} // namespace runtime::animation
