// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/animation_compression.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/model_animation.hpp>
#include <core/math/constants.hpp>
#include <core/math/curve.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>

namespace
{
    namespace math = core::math;

    constexpr float frame_rate = 60.0f;

    // hips -> thigh -> shin -> foot -> toe, a leg of a walker one metre tall.
    assets::gltf_document leg()
    {
        assets::gltf_document document;
        document.identity = "models/leg.glb";
        const std::vector<std::pair<const char*, math::vec3>> joints = {{"hips", {0.0f, 0.9f, 0.0f}},
                                                                        {"thigh", {0.1f, -0.05f, 0.0f}},
                                                                        {"shin", {0.0f, -0.42f, 0.0f}},
                                                                        {"foot", {0.0f, -0.4f, 0.0f}},
                                                                        {"toe", {0.0f, -0.05f, 0.12f}}};
        for (std::size_t i = 0; i < joints.size(); ++i)
        {
            assets::gltf_node node;
            node.name = joints[i].first;
            node.translation = joints[i].second;
            node.parent = i == 0 ? assets::gltf_npos : i - 1;
            if (i + 1 < joints.size())
            {
                node.children.push_back(i + 1);
            }
            document.nodes.push_back(node);
        }
        document.root_nodes = {0};
        return document;
    }

    math::quat about_x(float angle)
    {
        return math::quat_from_euler(math::vec3{angle, 0.0f, 0.0f});
    }

    // A walk cycle of @p seconds sampled at 60 frames a second: the hips
    // travel forwards and bob, the leg swings, and the hips' scale holds.
    assets::gltf_animation walk(float seconds)
    {
        assets::gltf_animation animation;
        animation.name = "walk";
        const int frames = static_cast<int>(std::lround(seconds * frame_rate));
        assets::gltf_node_track hips;
        hips.node = 0;
        std::vector<assets::gltf_node_track> leg(3);
        for (std::size_t j = 0; j < leg.size(); ++j)
        {
            leg[j].node = j + 1;
        }
        for (int f = 0; f <= frames; ++f)
        {
            const float t = static_cast<float>(f) / frame_rate;
            const float phase = 2.0f * math::pi * t / seconds;
            hips.translation.keys.push_back(
                {.time = t, .value = math::vec3{0.0f, 0.9f + 0.03f * std::sin(2.0f * phase), 1.5f * t}});
            hips.rotation.keys.push_back(
                {.time = t, .value = math::quat_from_euler({0.0f, 0.1f * std::sin(phase), 0.0f})});
            hips.scale.keys.push_back({.time = t, .value = math::vec3{1.0f, 1.0f, 1.0f}});
            leg[0].rotation.keys.push_back({.time = t, .value = about_x(0.5f * std::sin(phase))});
            leg[1].rotation.keys.push_back({.time = t, .value = about_x(0.4f * (1.0f - std::cos(phase)))});
            leg[2].rotation.keys.push_back({.time = t, .value = about_x(0.2f * std::sin(phase + 1.0f))});
        }
        animation.tracks.push_back(hips);
        for (assets::gltf_node_track& track : leg)
        {
            animation.tracks.push_back(track);
        }
        return animation;
    }

    // @p animation's pose channels as linear keys 240 times a second, so
    // the error is measured between the source's own keys as well.
    assets::gltf_animation dense(const assets::gltf_animation& animation, float seconds)
    {
        assets::gltf_animation out;
        out.name = animation.name;
        const int samples = static_cast<int>(std::lround(seconds * 240.0f));
        for (const assets::gltf_node_track& track : animation.tracks)
        {
            assets::gltf_node_track resampled;
            resampled.node = track.node;
            for (int s = 0; s <= samples; ++s)
            {
                const float t = seconds * static_cast<float>(s) / static_cast<float>(samples);
                if (!track.translation.empty())
                {
                    resampled.translation.keys.push_back({.time = t, .value = track.translation.sample(t)});
                }
                if (!track.rotation.empty())
                {
                    resampled.rotation.keys.push_back({.time = t, .value = track.rotation.sample(t)});
                }
                if (!track.scale.empty())
                {
                    resampled.scale.keys.push_back({.time = t, .value = track.scale.sample(t)});
                }
            }
            out.tracks.push_back(resampled);
        }
        return out;
    }

    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
} // namespace

TEST_CASE("animation compression: a walk cycle keeps every joint's shell within the bound and drops most keys")
{
    const assets::gltf_document document = leg();
    const assets::gltf_animation source = walk(0.8f);
    const assets::animation_compression_settings settings; // 0.1 mm at 3 cm from each joint
    const std::optional<assets::compressed_animation> compressed =
        assets::compress_animation(document, source, settings);
    REQUIRE(compressed.has_value());

    const assets::gltf_animation decoded = assets::decompress_animation(*compressed, "walk", {});
    const float measured = assets::animation_error(document, source, decoded, settings.shell_distance);
    CHECK(measured == doctest::Approx(compressed->error));
    CHECK(measured <= settings.max_error);
    // Between the source's keys too: the source sampled 240 times a second.
    CHECK(assets::animation_error(document, dense(source, 0.8f), decoded, settings.shell_distance) <=
          settings.max_error);

    MESSAGE("walk: " << compressed->kept_keys << " of " << compressed->source_keys << " keys, "
                     << compressed->kept_bytes << " of " << compressed->source_bytes << " bytes, error " << measured
                     << " m");
    CHECK(compressed->source_keys == 6 * 49);
    CHECK(compressed->kept_keys < compressed->source_keys);
    CHECK(compressed->kept_bytes * 3 < compressed->source_bytes);

    // The hips' constant scale keeps only its ends, and their travel only
    // the keys its bob needs.
    CHECK(compressed->tracks[0].scale.times.size() == 2);
    CHECK(compressed->tracks[0].translation.times.size() < 49);
}

TEST_CASE("animation compression: a looser bound keeps fewer keys, and each stays within its own bound")
{
    const assets::gltf_document document = leg();
    const assets::gltf_animation source = walk(1.2f);
    std::size_t previous = 0;
    for (const float bound : {0.00001f, 0.0001f, 0.001f, 0.01f})
    {
        CAPTURE(bound);
        assets::animation_compression_settings settings;
        settings.max_error = bound;
        const std::optional<assets::compressed_animation> compressed =
            assets::compress_animation(document, source, settings);
        REQUIRE(compressed.has_value());
        const assets::gltf_animation decoded = assets::decompress_animation(*compressed, "walk", {});
        CHECK(assets::animation_error(document, source, decoded, settings.shell_distance) <= bound);
        if (previous != 0)
        {
            CHECK(compressed->kept_keys <= previous);
        }
        previous = compressed->kept_keys;
    }
}

TEST_CASE("animation compression: an error at a joint is measured where it moves the joints under it")
{
    assets::gltf_document document = leg();
    assets::gltf_animation a;
    a.tracks.resize(1);
    a.tracks[0].node = 0;
    a.tracks[0].rotation.keys = {{.time = 0.0f, .value = math::quat{}}, {.time = 1.0f, .value = math::quat{}}};
    assets::gltf_animation b = a;
    // A thousandth of a radian about x at the hips moves the toe's shell
    // point 3 cm ahead of it (0.92 m below the hips and 0.15 m ahead) by
    // about 0.93 mm.
    b.tracks[0].rotation.keys[1].value = about_x(0.001f);
    b.tracks[0].rotation.keys[0].value = about_x(0.001f);
    const float error = assets::animation_error(document, a, b, 0.03f);
    CHECK(error == doctest::Approx(0.001f * std::sqrt(0.92f * 0.92f + 0.15f * 0.15f)).epsilon(0.01));
    // A node neither animates nor sits under one is not measured.
    document.nodes[0].children.clear();
    document.nodes[1].parent = assets::gltf_npos;
    document.root_nodes = {0, 1};
    CHECK(assets::animation_error(document, a, b, 0.03f) == doctest::Approx(0.001f * 0.03f).epsilon(0.05));
}

TEST_CASE("animation compression: step and cubic-spline channels are fitted within the bound")
{
    const assets::gltf_document document = leg();
    assets::gltf_animation source;
    source.name = "mixed";
    assets::gltf_node_track hips;
    hips.node = 0;
    // A step channel that repeats each value four times.
    hips.translation.mode = math::interpolation::step;
    for (int k = 0; k < 16; ++k)
    {
        hips.translation.keys.push_back(
            {.time = static_cast<float>(k) * 0.1f, .value = math::vec3{0.0f, 0.9f, static_cast<float>(k / 4) * 0.2f}});
    }
    // A cubic spline swinging the thigh, keyed 60 times a second with the
    // swing's own tangents, as an exporter writes one.
    assets::gltf_node_track thigh;
    thigh.node = 1;
    thigh.rotation.mode = math::interpolation::cubic_spline;
    for (int k = 0; k <= 90; ++k)
    {
        const float t = static_cast<float>(k) / frame_rate;
        const float angle = 0.5f * std::sin(4.0f * t);
        const float rate = 2.0f * std::cos(4.0f * t);
        const math::quat tangent{
            -0.5f * rate * std::sin(0.5f * angle), 0.5f * rate * std::cos(0.5f * angle), 0.0f, 0.0f};
        thigh.rotation.keys.push_back(
            {.time = t, .value = about_x(angle), .in_tangent = tangent, .out_tangent = tangent});
    }
    source.tracks = {hips, thigh};

    const assets::animation_compression_settings settings;
    const std::optional<assets::compressed_animation> compressed =
        assets::compress_animation(document, source, settings);
    REQUIRE(compressed.has_value());
    // The step channel keeps the key where each new value starts and its last key.
    CHECK(compressed->tracks[0].translation.mode == math::interpolation::step);
    std::vector<float> starts;
    for (const int k : {0, 4, 8, 12, 15})
    {
        starts.push_back(static_cast<float>(k) * 0.1f);
    }
    CHECK(compressed->tracks[0].translation.times == starts);
    // The spline is sampled into a linear channel, which takes less room.
    CHECK(compressed->tracks[1].rotation.mode == math::interpolation::linear);
    CHECK(compressed->kept_bytes < compressed->source_bytes);
    const assets::gltf_animation decoded = assets::decompress_animation(*compressed, "mixed", {});
    CHECK(assets::animation_error(document, source, decoded, settings.shell_distance) <= settings.max_error);
}

TEST_CASE("animation compression: quantised channels decode to within half a step, rotations in either hemisphere")
{
    assets::quantized_channel channel;
    channel.components = 3;
    channel.times = {0.0f, 1.0f};
    channel.minimum = {-1.0f, 2.0f, 0.0f, 0.0f};
    channel.extent = {2.0f, 0.0f, 1.0f, 0.0f};
    channel.values = {0, 0, 65535, 65535, 0, 32768};
    const math::curve<math::vec3> decoded = assets::decode_vec3(channel);
    REQUIRE(decoded.keys.size() == 2);
    CHECK(decoded.keys[0].value.x == -1.0f);
    CHECK(decoded.keys[0].value.y == 2.0f);
    CHECK(decoded.keys[0].value.z == 1.0f);
    CHECK(decoded.keys[1].value.x == 1.0f);
    CHECK(decoded.keys[1].value.z == doctest::Approx(0.5f).epsilon(1.0 / 65535.0));

    // A rotation track whose keys flip between q and -q decodes to the same
    // rotations, renormalised.
    const assets::gltf_document document = leg();
    assets::gltf_animation source;
    assets::gltf_node_track shin;
    shin.node = 2;
    for (int k = 0; k < 10; ++k)
    {
        const math::quat q = about_x(0.1f * static_cast<float>(k));
        shin.rotation.keys.push_back({.time = static_cast<float>(k) * 0.1f, .value = k % 2 == 0 ? q : -q});
    }
    source.tracks = {shin};
    const assets::animation_compression_settings settings;
    const std::optional<assets::compressed_animation> compressed =
        assets::compress_animation(document, source, settings);
    REQUIRE(compressed.has_value());
    CHECK(compressed->tracks[0].rotation.quantized);
    const math::curve<math::quat> rotation = assets::decode_quat(compressed->tracks[0].rotation);
    for (const math::keyframe<math::quat>& key : rotation.keys)
    {
        CHECK(math::dot(key.value, key.value) == doctest::Approx(1.0f));
        const math::quat expected = shin.rotation.sample(key.time);
        CHECK(std::abs(math::dot(key.value, expected)) == doctest::Approx(1.0f).epsilon(1e-6));
    }
    CHECK(assets::animation_error(document, source, assets::decompress_animation(*compressed, "", {}), 0.03f) <=
          settings.max_error);
}

TEST_CASE("animation compression: a channel too wide for 16 bits within the bound keeps its values as floats")
{
    const assets::gltf_document document = leg();
    assets::gltf_animation source;
    assets::gltf_node_track hips;
    hips.node = 0;
    // A kilometre of travel, curving, so its keys stay.
    for (int k = 0; k <= 20; ++k)
    {
        const float t = static_cast<float>(k);
        hips.translation.keys.push_back({.time = t, .value = math::vec3{30.0f * std::sin(t * 0.3f), 0.9f, 50.0f * t}});
    }
    source.tracks = {hips};
    const assets::animation_compression_settings settings;
    const std::optional<assets::compressed_animation> compressed =
        assets::compress_animation(document, source, settings);
    REQUIRE(compressed.has_value());
    CHECK_FALSE(compressed->tracks[0].translation.quantized);
    CHECK(compressed->tracks[0].translation.exact.size() == compressed->tracks[0].translation.times.size() * 3);
    const assets::gltf_animation decoded = assets::decompress_animation(*compressed, "", {});
    CHECK(assets::animation_error(document, source, decoded, settings.shell_distance) <= settings.max_error);
}

TEST_CASE("animation compression: the meta turns it off or sets its bound, and malformed settings are refused")
{
    std::string error;
    std::optional<assets::model_animation_settings> settings =
        assets::read_model_animation_settings(nlohmann::json::parse(R"({ "scale": 1 })"), error);
    REQUIRE(settings.has_value());
    CHECK(settings->compression.enabled);
    CHECK(settings->compression.max_error == doctest::Approx(0.0001f));
    CHECK(settings->compression.shell_distance == doctest::Approx(0.03f));

    settings = assets::read_model_animation_settings(
        nlohmann::json::parse(R"({ "animation": { "compression": false } })"), error);
    REQUIRE(settings.has_value());
    CHECK_FALSE(settings->compression.enabled);
    CHECK_FALSE(assets::compress_animation(leg(), walk(0.8f), settings->compression).has_value());

    settings = assets::read_model_animation_settings(
        nlohmann::json::parse(R"({ "animation": { "compression": { "max_error": 0.001, "shell_distance": 0.1 } } })"),
        error);
    REQUIRE(settings.has_value());
    CHECK(settings->compression.max_error == doctest::Approx(0.001f));
    CHECK(settings->compression.shell_distance == doctest::Approx(0.1f));

    for (const std::string_view text : {R"({ "animation": { "compression": true } })",
                                        R"({ "animation": { "compression": 3 } })",
                                        R"({ "animation": { "compression": { "max_error": 0 } } })",
                                        R"({ "animation": { "compression": { "shell_distance": "far" } } })"})
    {
        CAPTURE(text);
        error.clear();
        CHECK_FALSE(assets::read_model_animation_settings(nlohmann::json::parse(text), error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("animation compression: a cooked model stores the compressed form, smaller, and reads back its curves")
{
    assets::gltf_document document = leg();
    assets::gltf_animation source = walk(0.8f);
    source.events = {{0.0f, "footstep", "left"}, {0.4f, "footstep", "right"}};
    document.animations = {source};

    const assets::animation_compression_settings settings;
    const std::vector<std::optional<assets::compressed_animation>> compressed = {
        assets::compress_animation(document, source, settings)};
    REQUIRE(compressed[0].has_value());

    const std::vector<std::byte> plain = assets::write_cooked_model(document, core::os::utf8_path("/content"));
    const std::vector<std::byte> packed =
        assets::write_cooked_model(document, core::os::utf8_path("/content"), {}, compressed);
    MESSAGE("cooked walk: " << packed.size() << " bytes compressed, " << plain.size() << " as curves");
    CHECK(packed.size() * 3 < plain.size());

    const assets::gltf_document cooked = assets::read_cooked_model(
        as_text(packed), "models/leg.glb", [](const std::string&) { return std::optional<assets::image>{}; });
    REQUIRE(cooked.animations.size() == 1);
    const assets::gltf_animation& read = cooked.animations[0];
    CHECK(read.name == "walk");
    REQUIRE(read.events.size() == 2);
    CHECK(read.events[1].data == "right");

    // What a cooked build reads is exactly what the cook measured.
    const assets::gltf_animation expected = assets::decompress_animation(*compressed[0], "walk", source.events);
    REQUIRE(read.tracks.size() == expected.tracks.size());
    for (std::size_t t = 0; t < read.tracks.size(); ++t)
    {
        CHECK(read.tracks[t].node == expected.tracks[t].node);
        REQUIRE(read.tracks[t].rotation.keys.size() == expected.tracks[t].rotation.keys.size());
        for (std::size_t k = 0; k < read.tracks[t].rotation.keys.size(); ++k)
        {
            CHECK(read.tracks[t].rotation.keys[k].time == expected.tracks[t].rotation.keys[k].time);
            CHECK(read.tracks[t].rotation.keys[k].value.w == expected.tracks[t].rotation.keys[k].value.w);
            CHECK(read.tracks[t].rotation.keys[k].value.x == expected.tracks[t].rotation.keys[k].value.x);
        }
    }
    CHECK(assets::animation_error(document, source, read, settings.shell_distance) <= settings.max_error);

    // A model written without compression reads back its curves as they are.
    const assets::gltf_document as_curves = assets::read_cooked_model(
        as_text(plain), "models/leg.glb", [](const std::string&) { return std::optional<assets::image>{}; });
    CHECK(assets::animation_error(document, source, as_curves.animations[0], settings.shell_distance) == 0.0f);
}
