// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lens_settings.hpp
 * @brief A camera's lens: its focal length, aperture and focus, and the shape of its aperture.
 */

#pragma once

#include <cstdint>

namespace rendering_engine
{
    /**
     * @brief The lens of a camera (@c camera::set_lens), whose depth of field
     *        the renderer simulates while @ref depth_of_field is on.
     *
     * A thin lens of focal length @ref focal_length stopped down to the
     * f-number @ref aperture and focused at @ref focus_distance: a point at
     * another distance spreads over a disc on the sensor, its circle of
     * confusion, which the depth-of-field pass draws as the point's blur
     * (@c depth_of_field_pass). The camera's field of view keeps framing the
     * image: with it the focal length gives the height of the sensor the
     * image is taken on, 2 f tan(fov / 2), so a longer lens at the same field
     * of view stands for a larger sensor, and a shallower depth of field, as
     * on a real camera of that framing. The aperture's shape, the shape a
     * point's blur takes (its bokeh), is a regular polygon of
     * @ref blade_count blades, or a disc for fewer than three.
     *
     * Plain settings with no validation of their own: @c camera::set_lens
     * holds each field to its range (@ref min_aperture and the rest).
     */
    struct lens_settings
    {
        /// Whether the camera's view blurs what lies off its focus; off by
        /// default. The renderer's @c post_settings::depth_of_field can still
        /// turn the effect off for every camera.
        bool depth_of_field{false};

        /// Distance from the camera, along its forward axis and in world
        /// units, of the plane in perfect focus.
        float focus_distance{10.0f};

        /// The f-number: the focal length over the aperture's diameter. A
        /// smaller number opens the aperture and shallows the depth of field.
        float aperture{2.8f};

        /// Focal length, in millimetres.
        float focal_length{50.0f};

        /// Blades of the aperture: a point's blur is a regular polygon of
        /// this many sides, or a disc below three.
        int32_t blade_count{0};

        /// Rotation of the aperture's polygon, in radians, from its first
        /// corner on the image's +x axis.
        float blade_rotation{0.0f};

        /// The smallest f-number @c camera::set_lens keeps (an f/0.7 lens).
        static constexpr float min_aperture = 0.7f;
        /// The largest f-number @c camera::set_lens keeps.
        static constexpr float max_aperture = 64.0f;
        /// The shortest focal length, in millimetres, @c camera::set_lens keeps.
        static constexpr float min_focal_length = 1.0f;
        /// The longest focal length, in millimetres, @c camera::set_lens keeps.
        static constexpr float max_focal_length = 2000.0f;
        /// The nearest focus distance @c camera::set_lens keeps, in world units.
        static constexpr float min_focus_distance = 0.01f;
        /// The farthest focus distance @c camera::set_lens keeps, in world
        /// units: as good as infinity for any scene.
        static constexpr float max_focus_distance = 1.0e6f;
        /// The most blades @c camera::set_lens keeps.
        static constexpr int32_t max_blade_count = 16;

        constexpr bool operator==(const lens_settings& other) const noexcept = default;
    };
} // namespace rendering_engine
