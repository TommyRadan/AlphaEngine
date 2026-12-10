// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/cooked_model.hpp>
#include <assets/face_asset.hpp>
#include <assets/face_rig.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/model_animation.hpp>
#include <core/math/constants.hpp>
#include <core/os/os.hpp>

// The face rig: its shapes, a model's map of them read from its meta and
// resolved against a mesh's targets, carried by a cooked model, and a face
// asset's expressions.
namespace
{
    std::optional<assets::model_animation_settings> read(std::string_view text, std::string& error)
    {
        return assets::read_model_animation_settings(nlohmann::json::parse(text), error);
    }

    std::string refusal(std::string_view text)
    {
        std::string error;
        CHECK_FALSE(read(text, error).has_value());
        return error;
    }

    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    bool contains(const std::string& text, std::string_view part)
    {
        return text.find(part) != std::string::npos;
    }
} // namespace

TEST_CASE("face rig: every shape has ARKit's name and is found by it")
{
    for (std::size_t s = 0; s < assets::face_shape_count; ++s)
    {
        const auto shape = static_cast<assets::face_shape>(s);
        const std::string_view name = assets::face_shape_name(shape);
        REQUIRE_FALSE(name.empty());
        CHECK(assets::find_face_shape(name) == shape);
    }
    CHECK(assets::face_shape_name(assets::face_shape::jaw_open) == "jawOpen");
    CHECK(assets::face_shape_name(assets::face_shape::tongue_out) == "tongueOut");
    CHECK(assets::find_face_shape("eyeBlink_L") == std::nullopt);
    CHECK(assets::find_face_shape("") == std::nullopt);
}

TEST_CASE("face rig: a face map resolves against a mesh's targets by its names, then ARKit's, missing ones listed")
{
    assets::face_map map;
    map.present = true;
    map.targets[static_cast<std::size_t>(assets::face_shape::jaw_open)] = "Mouth_Open";
    map.targets[static_cast<std::size_t>(assets::face_shape::eye_blink_left)] = "Blink.L";
    map.targets[static_cast<std::size_t>(assets::face_shape::eye_blink_right)] = "Blink.R";
    const std::vector<std::string> names{
        "Mouth_Open", "Blink.L", "browinnerup", "mouthSmileLeft", "mouthSmileLeft", "jawOpen", "MouthSmileRight"};
    std::vector<std::string> missing;
    const assets::face_targets resolved = assets::resolve_face_targets(map, names, &missing);
    // Mapped by name, even with a target of ARKit's name beside it.
    CHECK(resolved[assets::face_shape::jaw_open] == 0);
    CHECK(resolved[assets::face_shape::eye_blink_left] == 1);
    // Mapped to a target the mesh lacks: listed and left out.
    CHECK(resolved[assets::face_shape::eye_blink_right] == assets::face_targets::npos);
    CHECK(missing == std::vector<std::string>{"Blink.R"});
    // Unmapped: the target of ARKit's name, the first of two, else ignoring case.
    CHECK(resolved[assets::face_shape::mouth_smile_left] == 3);
    CHECK(resolved[assets::face_shape::mouth_smile_right] == 6);
    CHECK(resolved[assets::face_shape::brow_inner_up] == 2);
    CHECK(resolved[assets::face_shape::cheek_puff] == assets::face_targets::npos);
    CHECK(resolved.count() == 5);

    // A mesh with no targets reaches no shape.
    CHECK(assets::resolve_face_targets(map, {}).count() == 0);
}

TEST_CASE("face rig: a meta maps shapes to targets and the jaw and eyes to nodes, with their axes and angles")
{
    std::string error;
    const std::optional<assets::model_animation_settings> settings = read(R"({ "animation": { "face": {
        "shapes": { "jawOpen": "Mouth_Open", "eyeBlinkLeft": "Blink.L" },
        "jaw": { "joint": "jaw", "pitch_axis": [0, 0, 2], "angle": 20 },
        "left_eye": { "joint": "eye.L" },
        "right_eye": { "joint": "eye.R", "yaw_axis": [0, 0, 1], "angle": 10 } } } })",
                                                                          error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    const assets::face_map& face = settings->face;
    CHECK(face.present);
    CHECK(face[assets::face_shape::jaw_open] == "Mouth_Open");
    CHECK(face[assets::face_shape::eye_blink_left] == "Blink.L");
    CHECK(face[assets::face_shape::cheek_puff].empty());
    CHECK(face.jaw.joint == "jaw");
    CHECK(face.jaw.pitch_axis == core::math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(face.jaw.angle == doctest::Approx(20.0f * core::math::pi / 180.0f));
    CHECK(face.left_eye.angle == doctest::Approx(30.0f * core::math::pi / 180.0f));
    CHECK(face.right_eye.yaw_axis == core::math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(face.right_eye.angle == doctest::Approx(10.0f * core::math::pi / 180.0f));

    // An empty face object still makes a face, whose targets carry ARKit's names.
    const std::optional<assets::model_animation_settings> empty = read(R"({ "animation": { "face": { } } })", error);
    REQUIRE(empty.has_value());
    CHECK(empty->face.present);
    const std::optional<assets::model_animation_settings> none = read(R"({ "animation": { } })", error);
    REQUIRE(none.has_value());
    CHECK_FALSE(none->face.present);

    // The document takes the face; a joint no node is named is listed and left out.
    assets::gltf_document document;
    for (const char* name : {"head", "jaw", "eye.L"})
    {
        assets::gltf_node node;
        node.name = name;
        document.nodes.push_back(node);
    }
    CHECK(assets::apply_face_rig(document, *settings) == std::vector<std::string>{"eye.R"});
    CHECK(document.face.present);
    CHECK(document.face.jaw.joint == "jaw");
    CHECK(document.face.left_eye.joint == "eye.L");
    CHECK(document.face.right_eye.joint.empty());
    CHECK(document.face[assets::face_shape::jaw_open] == "Mouth_Open");
    CHECK(assets::apply_face_rig(document, *none).empty());
    CHECK(document.face.present);
}

TEST_CASE("face rig: a malformed face in a meta is refused with the reason")
{
    CHECK(contains(refusal(R"({ "animation": { "face": [] } })"), "\"animation.face\" is not an object"));
    CHECK(contains(refusal(R"({ "animation": { "face": { "shapes": { "mouthOpen": "a" } } } })"),
                   "'mouthOpen', which is no shape"));
    CHECK(
        contains(refusal(R"({ "animation": { "face": { "shapes": { "jawOpen": 3 } } } })"), "'jawOpen' is not mapped"));
    CHECK(contains(refusal(R"({ "animation": { "face": { "jaw": { "angle": 20 } } } })"), "has no \"joint\""));
    CHECK(contains(refusal(R"({ "animation": { "face": { "left_eye": { "joint": "e", "yaw_axis": [0, 1] } } } })"),
                   "not an array of three numbers"));
    CHECK(contains(refusal(R"({ "animation": { "face": { "jaw": { "joint": "j", "pitch_axis": [0, 0, 0] } } } })"),
                   "has no length"));
    CHECK(contains(refusal(R"({ "animation": { "face": { "jaw": { "joint": "j", "angle": "wide" } } } })"),
                   "\"angle\" is not a number"));
}

TEST_CASE("face rig: a cooked model carries its face, and one without a face reads without one")
{
    assets::gltf_document source;
    source.identity = "models/face.glb";
    source.face.present = true;
    source.face.targets[static_cast<std::size_t>(assets::face_shape::jaw_open)] = "Mouth_Open";
    source.face.jaw.joint = "jaw";
    source.face.jaw.pitch_axis = core::math::vec3{0.0f, 0.0f, 1.0f};
    source.face.jaw.angle = 0.5f;
    source.face.right_eye.joint = "eye.R";
    const auto none = [](const std::string&) { return std::optional<assets::image>{}; };
    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    const assets::gltf_document read = assets::read_cooked_model(as_text(bytes), "models/face.glb", none);
    CHECK(read.face == source.face);

    assets::gltf_document plain;
    plain.identity = "models/plain.glb";
    const std::vector<std::byte> plain_bytes = assets::write_cooked_model(plain, core::os::utf8_path("/content"));
    CHECK_FALSE(assets::read_cooked_model(as_text(plain_bytes), "models/plain.glb", none).face.present);
}

TEST_CASE("face rig: a face asset reads its expressions as weights over the rig's shapes")
{
    std::string error;
    const std::optional<assets::face_asset> face = assets::parse_face_asset(R"({
        "format": "alphaengine.face", "version": 1,
        "expressions": {
            "smile": { "mouthSmileLeft": 1, "mouthSmileRight": 1, "cheekSquintLeft": 0.4 },
            "surprise": { "browInnerUp": 1, "jawOpen": 0.3 } } })",
                                                                            "faces/hero.face.json",
                                                                            error);
    REQUIRE_MESSAGE(face.has_value(), error);
    REQUIRE(face->expressions.size() == 2);
    const assets::face_expression* smile = face->find_expression("smile");
    REQUIRE(smile != nullptr);
    REQUIRE(smile->weights.size() == 3);
    const auto cheek =
        std::find_if(smile->weights.begin(),
                     smile->weights.end(),
                     [](const auto& weight) { return weight.first == assets::face_shape::cheek_squint_left; });
    REQUIRE(cheek != smile->weights.end());
    CHECK(cheek->second == doctest::Approx(0.4f));
    CHECK(face->find_expression("frown") == nullptr);

    CHECK(assets::is_face_path("faces/hero.face.json"));
    CHECK(assets::is_face_path("faces/HERO.FACE.JSON"));
    CHECK_FALSE(assets::is_face_path("faces/hero.json"));

    const auto refused = [](std::string_view text)
    {
        std::string reason;
        CHECK_FALSE(assets::parse_face_asset(text, "faces/bad.face.json", reason).has_value());
        CHECK(contains(reason, "faces/bad.face.json"));
        return reason;
    };
    CHECK(contains(refused("[]"), "not a JSON object"));
    CHECK(contains(refused(R"({ "format": "alphaengine.sound", "version": 1 })"), "is not a face"));
    CHECK(contains(refused(R"({ "format": "alphaengine.face", "version": 2 })"), "version"));
    CHECK(contains(refused(R"({ "format": "alphaengine.face", "version": 1, "expressions": [] })"),
                   "not an object of expressions"));
    CHECK(contains(refused(R"({ "format": "alphaengine.face", "version": 1, "expressions": { "a": { "grin": 1 } } })"),
                   "'grin', which is no shape"));
    CHECK(contains(
        refused(R"({ "format": "alphaengine.face", "version": 1, "expressions": { "a": { "jawOpen": 1.5 } } })"),
        "not a number from 0 to 1"));
}
