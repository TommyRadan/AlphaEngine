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

TEST_CASE("morph weights: a cross-fade blends each layer's weights, a layer that drives none counting as rest")
{
    using runtime::animation::blend_clip_weights;
    using runtime::animation::weighted_clip_sample;

    const animation_clip blink = blink_clip();
    joint_track posed;
    posed.joint = 1;
    posed.translation.keys = {{.time = 0.0f, .value = math::vec3{0.0f, 0.0f, 0.0f}}};
    const animation_clip walk{"walk", {posed}};
    const std::array<float, 2> rest{0.2f, 0.4f};
    std::vector<float> out;

    // A quarter of blink at 1.5 s (weights 0.75 and 0.75) and three
    // quarters of walk, which leaves the weights at rest.
    const std::array<weighted_clip_sample, 2> fade{weighted_clip_sample{&blink, 1.5f, 0.5f},
                                                   weighted_clip_sample{&walk, 0.0f, 1.5f}};
    blend_clip_weights(fade, 1, rest, 2, out);
    REQUIRE(out.size() == 2);
    CHECK(out[0] == doctest::Approx(0.25f * 0.75f + 0.75f * 0.2f));
    CHECK(out[1] == doctest::Approx(0.25f * 0.75f + 0.75f * 0.4f));

    // The bind-pose layer (no clip) counts as rest too.
    const std::array<weighted_clip_sample, 2> from_bind{weighted_clip_sample{nullptr, 0.0f, 1.0f},
                                                        weighted_clip_sample{&blink, 0.5f, 1.0f}};
    blend_clip_weights(from_bind, 1, rest, 2, out);
    CHECK(out[0] == doctest::Approx(0.5f * 0.2f + 0.5f * 0.25f));
    CHECK(out[1] == doctest::Approx(0.5f * 0.4f + 0.5f * 0.25f));
}

TEST_CASE("morph weights: one layer gives its own weights, no layer the rest, padded to the target count")
{
    using runtime::animation::blend_clip_weights;
    using runtime::animation::weighted_clip_sample;

    const animation_clip blink = blink_clip();
    const std::array<float, 1> rest{0.6f};
    std::vector<float> out;

    // No layer: the rest weights, and 0 for a target past them.
    blend_clip_weights({}, 1, rest, 3, out);
    REQUIRE(out.size() == 3);
    CHECK(out[0] == doctest::Approx(0.6f));
    CHECK(out[1] == 0.0f);
    CHECK(out[2] == 0.0f);

    // One layer counts whole whatever its weight, even 0.
    const std::array<weighted_clip_sample, 1> alone{weighted_clip_sample{&blink, 1.0f, 0.0f}};
    blend_clip_weights(alone, 1, rest, 2, out);
    REQUIRE(out.size() == 2);
    CHECK(out[0] == doctest::Approx(0.5f));
    CHECK(out[1] == doctest::Approx(0.75f));

    // Another joint's weights are not this clip's: the rest stays.
    blend_clip_weights(alone, 0, rest, 1, out);
    CHECK(out[0] == doctest::Approx(0.6f));
}
