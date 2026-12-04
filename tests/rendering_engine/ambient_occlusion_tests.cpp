// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <span>
#include <string>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/vec3.hpp>
#include <core/settings_registry.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/passes/ambient_occlusion.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/settings_registration.hpp>

namespace
{
    using core::math::vec3;
    using rendering_engine::gtao_slice_visibility;

    constexpr vec3 view_vector{0.0f, 0.0f, 1.0f};

    // The slice visibility averaged over @p slices directions spread evenly
    // about the view vector, each with the horizons @p horizon gives it.
    template<typename Horizon>
    float average_visibility(const vec3& normal, int slices, Horizon horizon)
    {
        float sum = 0.0f;
        for (int slice = 0; slice < slices; ++slice)
        {
            const float angle = (static_cast<float>(slice) + 0.5f) * core::math::pi / static_cast<float>(slices);
            const vec3 direction{std::cos(angle), std::sin(angle), 0.0f};
            float positive = -1.0f;
            float negative = -1.0f;
            horizon(direction, positive, negative);
            sum += gtao_slice_visibility(normal, view_vector, direction, positive, negative);
        }
        return sum / static_cast<float>(slices);
    }

    void unoccluded(const vec3& /*direction*/, float& /*positive*/, float& /*negative*/) {}
} // namespace

TEST_CASE("ambient occlusion: an unoccluded pixel sees its whole hemisphere, whatever its normal")
{
    for (const float tilt : {0.0f, 0.3f, 0.7f, 1.2f})
    {
        CAPTURE(tilt);
        const vec3 normal = core::math::normalize(vec3{std::sin(tilt), 0.2f * std::sin(tilt), std::cos(tilt)});
        CHECK(average_visibility(normal, 512, unoccluded) == doctest::Approx(1.0f).epsilon(0.01));
    }
}

TEST_CASE("ambient occlusion: an open surface seen at an angle keeps full visibility through the shaders' order")
{
    // The search stores each pixel's slices averaged, unclamped; the
    // temporal stage averages the frames' rotations; the upsample clamps and
    // shades last. One pixel's few slices exceed 1 for a tilted normal, so
    // clamping them first would bias the open surface dark.
    using rendering_engine::ambient_occlusion_quality;
    constexpr int rotations = 256;
    for (const ambient_occlusion_quality quality : {ambient_occlusion_quality::low, ambient_occlusion_quality::medium})
    {
        const auto slices = static_cast<int>(rendering_engine::ambient_occlusion_sampling_for(quality).slices);
        for (const float degrees : {45.0f, 60.0f, 75.0f})
        {
            CAPTURE(slices);
            CAPTURE(degrees);
            const float tilt = degrees * core::math::pi / 180.0f;
            const vec3 normal{std::sin(tilt), 0.0f, std::cos(tilt)};
            float accumulated = 0.0f;
            float clamped_first = 0.0f;
            for (int rotation = 0; rotation < rotations; ++rotation)
            {
                const float offset = (static_cast<float>(rotation) + 0.5f) / static_cast<float>(rotations);
                float pixel = 0.0f;
                for (int slice = 0; slice < slices; ++slice)
                {
                    const float angle =
                        (static_cast<float>(slice) + offset) * core::math::pi / static_cast<float>(slices);
                    const vec3 direction{std::cos(angle), std::sin(angle), 0.0f};
                    pixel += gtao_slice_visibility(normal, view_vector, direction, -1.0f, -1.0f);
                }
                pixel /= static_cast<float>(slices);
                accumulated += pixel;
                clamped_first += std::min(pixel, 1.0f);
            }
            accumulated /= static_cast<float>(rotations);
            clamped_first /= static_cast<float>(rotations);
            CHECK(rendering_engine::ambient_occlusion_shade(accumulated, 1.0f) == doctest::Approx(1.0f).epsilon(0.01));
            CHECK(clamped_first < accumulated);
        }
    }
}

TEST_CASE("ambient occlusion: a slice facing the view sees each side's arc down to its horizon")
{
    const vec3 direction{1.0f, 0.0f, 0.0f};

    // Nothing in the way: both quarter circles.
    CHECK(gtao_slice_visibility(view_vector, view_vector, direction, -1.0f, -1.0f) == doctest::Approx(1.0f));
    // An occluder straight along the view on one side closes that side.
    CHECK(gtao_slice_visibility(view_vector, view_vector, direction, 1.0f, -1.0f) == doctest::Approx(0.5f));
    CHECK(gtao_slice_visibility(view_vector, view_vector, direction, -1.0f, 1.0f) == doctest::Approx(0.5f));
    // Both sides closed: nothing is visible.
    CHECK(gtao_slice_visibility(view_vector, view_vector, direction, 1.0f, 1.0f) == doctest::Approx(0.0f));
    // A horizon 45 degrees up on one side leaves that side half of its
    // cosine-weighted arc: (1 - cos(pi / 2)) / 4 of the quarter's 1 / 2.
    const float cos45 = std::sqrt(0.5f);
    CHECK(gtao_slice_visibility(view_vector, view_vector, direction, cos45, -1.0f) == doctest::Approx(0.75f));
}

TEST_CASE("ambient occlusion: a pixel in a crease sees less than one on the open floor, and more horizon less")
{
    // A floor facing the view, with a wall rising on the +x side whose
    // horizon stands at the given angle from the view vector.
    const vec3 normal = view_vector;
    const auto wall = [](float horizon_angle)
    {
        return [horizon_angle](const vec3& direction, float& positive, float& negative)
        {
            if (direction.x > 0.0f)
            {
                positive = std::cos(horizon_angle);
            }
            else if (direction.x < 0.0f)
            {
                negative = std::cos(horizon_angle);
            }
        };
    };
    const float open = average_visibility(normal, 256, unoccluded);
    const float low_wall = average_visibility(normal, 256, wall(1.2f));
    const float high_wall = average_visibility(normal, 256, wall(0.4f));
    CHECK(open == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(low_wall < open);
    CHECK(high_wall < low_wall);
    CHECK(high_wall > 0.5f);
}

TEST_CASE("ambient occlusion: a slice in the plane of the normal's tangent contributes nothing")
{
    // The normal is perpendicular to the slice's plane, which holds the view
    // and the direction: its projection there vanishes.
    CHECK(gtao_slice_visibility(vec3{0.0f, 1.0f, 0.0f}, view_vector, vec3{1.0f, 0.0f, 0.0f}, -1.0f, -1.0f) ==
          doctest::Approx(0.0f));
    // A direction along the view leaves no slice plane at all.
    CHECK(gtao_slice_visibility(view_vector, view_vector, view_vector, -1.0f, -1.0f) == 0.0f);
}

TEST_CASE("ambient occlusion: the sampling of each quality, the shade and the temporal weights")
{
    using rendering_engine::ambient_occlusion_quality;
    using rendering_engine::ambient_occlusion_sampling;
    CHECK(rendering_engine::ambient_occlusion_sampling_for(ambient_occlusion_quality::low) ==
          ambient_occlusion_sampling{1, 4});
    CHECK(rendering_engine::ambient_occlusion_sampling_for(ambient_occlusion_quality::medium) ==
          ambient_occlusion_sampling{2, 6});
    CHECK(rendering_engine::ambient_occlusion_sampling_for(ambient_occlusion_quality::high) ==
          ambient_occlusion_sampling{4, 8});

    CHECK(rendering_engine::ambient_occlusion_shade(0.25f, 1.0f) == doctest::Approx(0.25f));
    CHECK(rendering_engine::ambient_occlusion_shade(0.25f, 2.0f) == doctest::Approx(0.0625f));
    CHECK(rendering_engine::ambient_occlusion_shade(0.25f, 0.0f) == 1.0f);
    CHECK(rendering_engine::ambient_occlusion_shade(1.5f, 1.0f) == 1.0f);
    CHECK(rendering_engine::ambient_occlusion_shade(-0.5f, 1.0f) == 0.0f);

    CHECK(rendering_engine::ambient_occlusion_current_weight(0) == 1.0f);
    CHECK(rendering_engine::ambient_occlusion_current_weight(1) == 0.5f);
    CHECK(rendering_engine::ambient_occlusion_current_weight(3) == 0.25f);
    CHECK(rendering_engine::ambient_occlusion_current_weight(100) ==
          1.0f / static_cast<float>(rendering_engine::ambient_occlusion_history_frames));

    CHECK(rendering_engine::ambient_occlusion_extent(1920) == 960u);
    CHECK(rendering_engine::ambient_occlusion_extent(1081) == 541u);
    CHECK(rendering_engine::ambient_occlusion_extent(1) == 1u);
    CHECK(rendering_engine::ambient_occlusion_extent(0) == 1u);
}

TEST_CASE("ambient occlusion: the post settings, their command line and a camera's own")
{
    rendering_engine::post_process_settings post;
    core::settings_registry registry;
    rendering_engine::register_post_settings(registry, post);
    CHECK_FALSE(post.ambient_occlusion);
    CHECK(registry.help_lines_for("post").find("--ambient-occlusion-quality <q>") != std::string::npos);

    const std::vector<const char*> args{"--ambient-occlusion",
                                        "on",
                                        "--ambient-occlusion-radius",
                                        "2.5",
                                        "--ambient-occlusion-intensity",
                                        "1.5",
                                        "--ambient-occlusion-quality",
                                        "HIGH"};
    registry.apply_command_line(registry.parse_command_line(std::span<const char* const>{args}));
    CHECK(post.ambient_occlusion);
    CHECK(post.ambient_occlusion_radius == doctest::Approx(2.5f));
    CHECK(post.ambient_occlusion_intensity == doctest::Approx(1.5f));
    CHECK(post.ambient_occlusion_quality == rendering_engine::ambient_occlusion_level::high);

    const std::map<std::string, std::string> environment{{"ALPHAENGINE_AMBIENT_OCCLUSION_QUALITY", "low"}};
    registry.apply_environment(
        [&environment](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it == environment.end() ? nullptr : it->second.c_str();
        });
    CHECK(post.ambient_occlusion_quality == rendering_engine::ambient_occlusion_level::low);

    rendering_engine::perspective_camera camera{1.0f, 1.0f};
    CHECK_FALSE(camera.ambient_occlusion().has_value());
    rendering_engine::ambient_occlusion_settings own{};
    own.enabled = true;
    own.radius = 0.5f;
    camera.set_ambient_occlusion(own);
    REQUIRE(camera.ambient_occlusion().has_value());
    CHECK(*camera.ambient_occlusion() == own);
    CHECK(rendering_engine::ambient_occlusion_active(own));
    own.intensity = 0.0f;
    CHECK_FALSE(rendering_engine::ambient_occlusion_active(own));
    camera.set_ambient_occlusion(std::nullopt);
    CHECK_FALSE(camera.ambient_occlusion().has_value());
}
