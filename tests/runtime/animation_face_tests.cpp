// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/face_asset.hpp>
#include <assets/face_rig.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/face.hpp>

// A character's face layer: expressions eased by weight, blended into the
// face rig's shapes, added over a mesh's weights and turning its jaw.
namespace
{
    using assets::face_shape;
    using runtime::animation::face_shape_weights;
    using runtime::animation::face_state;

    std::shared_ptr<const assets::face_asset> make_face()
    {
        std::string error;
        std::optional<assets::face_asset> face = assets::parse_face_asset(R"({
            "format": "alphaengine.face", "version": 1,
            "expressions": {
                "smile": { "mouthSmileLeft": 1, "mouthSmileRight": 1, "jawOpen": 0.2 },
                "shout": { "jawOpen": 1, "browInnerUp": 0.5 } } })",
                                                                          "faces/test.face.json",
                                                                          error);
        REQUIRE_MESSAGE(face.has_value(), error);
        return std::make_shared<const assets::face_asset>(std::move(*face));
    }

    float shape(const face_state& face, face_shape which, float alpha = 1.0f)
    {
        face_shape_weights shapes{};
        face.shapes(alpha, shapes);
        return shapes[static_cast<std::size_t>(which)];
    }
} // namespace

TEST_CASE("face: an expression eases smoothly to its weight over the time asked, and at once without one")
{
    face_state face;
    face.set_asset(make_face());
    CHECK_FALSE(face.set_expression("frown", 1.0f, 1.0f));
    CHECK_FALSE(face.active());

    REQUIRE(face.set_expression("smile", 1.0f, 1.0f));
    face.advance(0.5f);
    CHECK(face.expression("smile") == doctest::Approx(0.5f));
    CHECK(face.changing());
    face.advance(0.25f);
    CHECK(face.expression("smile") == doctest::Approx(0.84375f));
    face.advance(0.5f);
    CHECK(face.expression("smile") == doctest::Approx(1.0f));
    face.advance(0.1f);
    CHECK(face.changing());
    face.advance(0.1f);
    CHECK_FALSE(face.changing());
    CHECK(face.active());

    // Between the last two steps, by the interpolation alpha.
    REQUIRE(face.set_expression("smile", 0.0f, 0.0f));
    CHECK(face.expression("smile") == 0.0f);
    face.advance(0.1f);
    face.set_expression("smile", 1.0f, 0.0f);
    CHECK(shape(face, face_shape::mouth_smile_left, 0.25f) == doctest::Approx(0.25f));

    // Weights are held from 0 to 1; a non-finite one is 0.
    face.set_expression("shout", 3.0f, 0.0f);
    CHECK(face.expression("shout") == 1.0f);
    face.set_expression("shout", std::numeric_limits<float>::quiet_NaN(), 0.0f);
    CHECK(face.expression("shout") == 0.0f);
}

TEST_CASE("face: the shapes are the expressions' weights summed and held to 1, kept across a new asset")
{
    face_state face;
    face.set_asset(make_face());
    face.set_expression("smile", 0.5f, 0.0f);
    face.set_expression("shout", 1.0f, 0.0f);
    face.advance(0.0f);
    CHECK(shape(face, face_shape::mouth_smile_left) == doctest::Approx(0.5f));
    CHECK(shape(face, face_shape::brow_inner_up) == doctest::Approx(0.5f));
    CHECK(shape(face, face_shape::jaw_open) == doctest::Approx(1.0f));
    CHECK(shape(face, face_shape::cheek_puff) == 0.0f);

    // A new asset keeps the weight of an expression it shares.
    face.set_asset(make_face());
    CHECK(face.expression("smile") == doctest::Approx(0.5f));
    face.set_asset(nullptr);
    CHECK(face.expression("smile") == 0.0f);
    CHECK_FALSE(face.set_expression("smile", 1.0f, 0.0f));
}

TEST_CASE("face: the shapes add over a mesh's weights through its targets, held from 0 to 1")
{
    assets::face_map map;
    map.present = true;
    map.targets[static_cast<std::size_t>(face_shape::jaw_open)] = "Mouth_Open";
    const assets::face_targets targets =
        assets::resolve_face_targets(map, std::vector<std::string>{"Blink", "Mouth_Open", "mouthSmileLeft"});

    face_shape_weights shapes{};
    shapes[static_cast<std::size_t>(face_shape::jaw_open)] = 0.5f;
    shapes[static_cast<std::size_t>(face_shape::mouth_smile_left)] = 0.75f;
    shapes[static_cast<std::size_t>(face_shape::cheek_puff)] = 1.0f;
    std::vector<float> weights{0.25f, 0.25f, 0.5f};
    CHECK(runtime::animation::add_face_shapes(shapes, targets, weights));
    CHECK(weights[0] == doctest::Approx(0.25f));
    CHECK(weights[1] == doctest::Approx(0.75f));
    CHECK(weights[2] == doctest::Approx(1.0f));

    const face_shape_weights none{};
    CHECK_FALSE(runtime::animation::add_face_shapes(none, targets, weights));
}

TEST_CASE("face: a face joint turns about its axes by the shapes' weights times its angle")
{
    assets::face_joint jaw;
    jaw.joint = "jaw";
    jaw.pitch_axis = core::math::vec3{1.0f, 0.0f, 0.0f};
    jaw.yaw_axis = core::math::vec3{0.0f, 1.0f, 0.0f};
    jaw.angle = core::math::half_pi;

    const core::math::vec3 forward{0.0f, 0.0f, 1.0f};
    const core::math::vec3 opened = runtime::animation::face_joint_turn(jaw, 1.0f, 0.0f) * forward;
    CHECK(opened.x == doctest::Approx(0.0f));
    CHECK(opened.y == doctest::Approx(-1.0f));
    CHECK(opened.z == doctest::Approx(0.0f));
    const core::math::vec3 half = runtime::animation::face_joint_turn(jaw, 0.0f, 0.5f) * forward;
    CHECK(half.x == doctest::Approx(0.70710678f));
    CHECK(half.z == doctest::Approx(0.70710678f));
    const core::math::vec3 still = runtime::animation::face_joint_turn(jaw, 0.0f, 0.0f) * forward;
    CHECK(still.z == doctest::Approx(1.0f));
}
