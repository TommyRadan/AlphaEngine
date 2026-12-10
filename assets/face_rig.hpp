// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file face_rig.hpp
 * @brief The face rig: the shapes every face is described by, whatever its
 *        own morph targets are called (ARKit's 52 blend shapes, the naming
 *        MetaHuman and many avatar formats share), and the map from those
 *        shapes to one model's morph targets and from its jaw and eyes to
 *        its joints, which expressions and visemes drive a face through.
 *
 * A model's meta maps the shapes to the names of its morph targets and the
 * jaw and eyes to the names of its nodes, under its @c settings:
 * @code{.json}
 * "settings": {
 *   "animation": {
 *     "face": {
 *       "shapes": { "jawOpen": "Mouth_Open", "eyeBlinkLeft": "Blink.L", "eyeBlinkRight": "Blink.R" },
 *       "jaw": { "joint": "jaw", "pitch_axis": [1, 0, 0], "yaw_axis": [0, 1, 0], "angle": 25 },
 *       "left_eye": { "joint": "eye.L", "angle": 30 },
 *       "right_eye": { "joint": "eye.R", "angle": 30 }
 *     }
 *   }
 * }
 * @endcode
 * A shape the meta does not map is the target of the shape's own name, if
 * the mesh has one (exactly, else ignoring case), so a model whose targets
 * carry ARKit's names needs only an empty @c face object. A mapped joint
 * turns with the shapes that move it: the jaw about its pitch axis by
 * @c jawOpen and about its yaw axis by @c jawLeft less @c jawRight, each eye
 * about its pitch axis by its @c eyeLookUp less its @c eyeLookDown and about
 * its yaw axis towards the face's left by its look out (the left eye's) or
 * in (the right eye's) less the other, each by up to its @c angle in
 * degrees (25 for the jaw, 30 for an eye by default) from the pose under
 * it. The axes are in the joint's own space, so a rig picks the ones that
 * turn its jaw open and to the face's left, and its eyes up and to the
 * face's left.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The shapes of the face rig, in ARKit's order. */
    enum class face_shape : uint8_t
    {
        eye_blink_left,
        eye_look_down_left,
        eye_look_in_left,
        eye_look_out_left,
        eye_look_up_left,
        eye_squint_left,
        eye_wide_left,
        eye_blink_right,
        eye_look_down_right,
        eye_look_in_right,
        eye_look_out_right,
        eye_look_up_right,
        eye_squint_right,
        eye_wide_right,
        jaw_forward,
        jaw_left,
        jaw_right,
        jaw_open,
        mouth_close,
        mouth_funnel,
        mouth_pucker,
        mouth_left,
        mouth_right,
        mouth_smile_left,
        mouth_smile_right,
        mouth_frown_left,
        mouth_frown_right,
        mouth_dimple_left,
        mouth_dimple_right,
        mouth_stretch_left,
        mouth_stretch_right,
        mouth_roll_lower,
        mouth_roll_upper,
        mouth_shrug_lower,
        mouth_shrug_upper,
        mouth_press_left,
        mouth_press_right,
        mouth_lower_down_left,
        mouth_lower_down_right,
        mouth_upper_up_left,
        mouth_upper_up_right,
        brow_down_left,
        brow_down_right,
        brow_inner_up,
        brow_outer_up_left,
        brow_outer_up_right,
        cheek_puff,
        cheek_squint_left,
        cheek_squint_right,
        nose_sneer_left,
        nose_sneer_right,
        tongue_out,
    };

    /** @brief How many shapes the face rig has. */
    inline constexpr std::size_t face_shape_count = 52;

    /** @brief The shape's name in a meta, a face asset and Lua: ARKit's, such as @c "jawOpen". */
    ALPHA_API std::string_view face_shape_name(face_shape shape) noexcept;

    /** @brief The shape named @p name (@ref face_shape_name), or @c std::nullopt. */
    ALPHA_API std::optional<face_shape> find_face_shape(std::string_view name) noexcept;

    /**
     * @brief A joint the face turns: its node's name (empty: none), the axes
     *        in its own space it turns about (open or up, and towards the
     *        face's left) and how far, in radians, a shape's full weight
     *        turns it.
     */
    struct face_joint
    {
        std::string joint;
        core::math::vec3 pitch_axis{1.0f, 0.0f, 0.0f};
        core::math::vec3 yaw_axis{0.0f, 1.0f, 0.0f};
        float angle{0.0f};

        bool operator==(const face_joint&) const = default;
    };

    /**
     * @brief One model's face rig: the morph target each shape is, by the
     *        target's name (empty: the shape's own name), and its jaw and
     *        eye joints.
     */
    struct ALPHA_API face_map
    {
        std::array<std::string, face_shape_count> targets;
        face_joint jaw;
        face_joint left_eye;
        face_joint right_eye;

        // Whether the model has a face at all: a meta's face object makes
        // one, even an empty one.
        bool present{false};

        /** @brief The target name shape @p shape is, as the meta maps it, or empty. */
        const std::string& operator[](face_shape shape) const noexcept
        {
            return targets[static_cast<std::size_t>(shape)];
        }

        bool operator==(const face_map&) const = default;
    };

    /** @brief The morph target, by index, each shape is on one mesh; @ref npos for one the mesh lacks. */
    struct ALPHA_API face_targets
    {
        /** @brief "The mesh has no target for this shape". */
        static constexpr std::size_t npos = static_cast<std::size_t>(-1);

        std::array<std::size_t, face_shape_count> indices;

        face_targets() noexcept
        {
            indices.fill(npos);
        }

        std::size_t operator[](face_shape shape) const noexcept
        {
            return indices[static_cast<std::size_t>(shape)];
        }

        /** @brief How many shapes the mesh has a target for. */
        std::size_t count() const noexcept;
    };

    /**
     * @brief Resolves @p map against a mesh's morph targets, @p names in
     *        target order: each shape the target its map names, else the
     *        target of the shape's own name, exactly and then ignoring case;
     *        of two targets of one name, the first. A shape the map names a
     *        target for that the mesh lacks is listed in @p missing (when
     *        given) by the target's name and left out.
     */
    ALPHA_API face_targets resolve_face_targets(const face_map& map,
                                                std::span<const std::string> names,
                                                std::vector<std::string>* missing = nullptr);
} // namespace assets
