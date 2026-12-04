// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <vector>

#include <core/math/curve.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/components/mesh_component.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::joint_track;

    math::curve<float> weight_curve(math::interpolation mode, std::vector<math::keyframe<float>> keys)
    {
        math::curve<float> curve;
        curve.mode = mode;
        curve.keys = std::move(keys);
        return curve;
    }

    // A clip whose joint 1 carries two weight curves (linear and step) and
    // whose joint 0 is posed only.
    animation_clip blink_clip()
    {
        joint_track posed;
        posed.joint = 0;
        posed.translation.keys = {{.time = 0.0f, .value = math::vec3{0.0f, 0.0f, 0.0f}},
                                  {.time = 0.5f, .value = math::vec3{1.0f, 0.0f, 0.0f}}};
        joint_track face;
        face.joint = 1;
        face.weights = {
            weight_curve(math::interpolation::linear, {{.time = 0.0f, .value = 0.0f}, {.time = 2.0f, .value = 1.0f}}),
            weight_curve(math::interpolation::step, {{.time = 0.0f, .value = 0.25f}, {.time = 1.0f, .value = 0.75f}}),
        };
        return animation_clip{"blink", {posed, face}};
    }
} // namespace

TEST_CASE("morph weights: a clip samples each target's weight curve at a time")
{
    const animation_clip clip = blink_clip();
    CHECK(clip.duration() == doctest::Approx(2.0f));
    CHECK(clip.animates(0));
    CHECK_FALSE(clip.animates(1));
    CHECK(clip.animates_weights(1));
    CHECK_FALSE(clip.animates_weights(0));

    std::array<float, 2> weights{9.0f, 9.0f};
    REQUIRE(clip.sample_weights(0.5f, 1, weights));
    CHECK(weights[0] == doctest::Approx(0.25f));
    CHECK(weights[1] == doctest::Approx(0.25f));
    REQUIRE(clip.sample_weights(1.5f, 1, weights));
    CHECK(weights[0] == doctest::Approx(0.75f));
    CHECK(weights[1] == doctest::Approx(0.75f));
    // Past the last key the curves hold their last values.
    REQUIRE(clip.sample_weights(5.0f, 1, weights));
    CHECK(weights[0] == doctest::Approx(1.0f));

    // A joint whose weights the clip does not drive keeps what it held.
    std::array<float, 2> untouched{0.5f, 0.5f};
    CHECK_FALSE(clip.sample_weights(1.0f, 0, untouched));
    CHECK(untouched[0] == 0.5f);
    CHECK(untouched[1] == 0.5f);
}

TEST_CASE("morph weights: targets past either end are left alone, and cubic splines follow their tangents")
{
    joint_track track;
    track.joint = 3;
    // glTF's cubic spline: value 0 then 1 over one second, with tangents of
    // 0 at both keys, so the halfway point is 0.5 and the quarter 0.15625.
    track.weights = {weight_curve(math::interpolation::cubic_spline,
                                  {{.time = 0.0f, .value = 0.0f, .in_tangent = 0.0f, .out_tangent = 0.0f},
                                   {.time = 1.0f, .value = 1.0f, .in_tangent = 0.0f, .out_tangent = 0.0f}}),
                     weight_curve(math::interpolation::linear, {}),
                     weight_curve(math::interpolation::linear, {{.time = 0.0f, .value = 0.5f}})};
    const animation_clip clip{"smile", {track}};

    std::array<float, 2> two{-1.0f, -1.0f};
    REQUIRE(clip.sample_weights(0.5f, 3, two));
    CHECK(two[0] == doctest::Approx(0.5f));
    // A curve with no keys leaves its target alone.
    CHECK(two[1] == -1.0f);
    REQUIRE(clip.sample_weights(0.25f, 3, two));
    CHECK(two[0] == doctest::Approx(0.15625f));

    // A span shorter than the curves takes the targets it has room for.
    std::array<float, 1> one{0.0f};
    REQUIRE(clip.sample_weights(1.0f, 3, one));
    CHECK(one[0] == doctest::Approx(1.0f));
}

TEST_CASE("morph weights: a mesh component without morph targets takes no weights")
{
    runtime::mesh_component empty;
    CHECK(empty.morph_target_count() == 0);
    CHECK(empty.find_morph_target("smile") == runtime::no_morph_target);
    CHECK_FALSE(empty.set_morph_weight(0, 1.0f));
    const std::array<float, 2> weights{0.5f, 0.5f};
    empty.set_morph_weights(weights);
    CHECK(empty.morph_weights().empty());
    CHECK(empty.morph_weight(0) == 0.0f);
}
