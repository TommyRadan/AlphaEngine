// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

// A cooked model keeps a material's KHR_materials_* extensions, each only
// where the material has it.

namespace
{
    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    assets::gltf_document cooked_and_read(const assets::gltf_document& source)
    {
        const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
        return assets::read_cooked_model(
            as_text(bytes), "models/materials.glb", [](const std::string&) { return std::optional<assets::image>{}; });
    }
} // namespace

TEST_CASE("cooked model: a material's extensions are kept, and a material without them reads without them")
{
    assets::gltf_document source;
    source.identity = "models/materials.glb";
    assets::gltf_material everything;
    everything.name = "everything";
    everything.clearcoat = assets::gltf_clearcoat{.factor = 0.8f,
                                                  .texture = 1,
                                                  .roughness_factor = 0.2f,
                                                  .roughness_texture = 2,
                                                  .normal_texture = 3,
                                                  .normal_scale = 0.5f};
    everything.sheen = assets::gltf_sheen{.color_factor = core::math::vec3{0.9f, 0.2f, 0.3f},
                                          .color_texture = 4,
                                          .roughness_factor = 0.6f,
                                          .roughness_texture = 5};
    everything.anisotropy = assets::gltf_anisotropy{.strength = 0.5f, .rotation = 1.25f, .texture = 6};
    everything.specular = assets::gltf_specular{
        .factor = 0.7f, .texture = 7, .color_factor = core::math::vec3{1.0f, 0.9f, 0.8f}, .color_texture = 8};
    everything.transmission = assets::gltf_transmission{.factor = 1.0f, .texture = 9};
    everything.volume = assets::gltf_volume{.thickness_factor = 0.2f,
                                            .thickness_texture = 10,
                                            .attenuation_distance = 0.5f,
                                            .attenuation_color = core::math::vec3{0.6f, 0.8f, 0.9f}};
    everything.ior = 1.45f;
    assets::gltf_material clear_glass;
    clear_glass.name = "clear_glass";
    clear_glass.volume = assets::gltf_volume{};
    assets::gltf_material plain;
    plain.name = "plain";
    plain.double_sided = true;
    source.materials = {everything, clear_glass, plain};

    const assets::gltf_document read = cooked_and_read(source);
    REQUIRE(read.materials.size() == 3);

    const assets::gltf_material& got = read.materials[0];
    REQUIRE(got.clearcoat.has_value());
    CHECK(got.clearcoat->factor == 0.8f);
    CHECK(got.clearcoat->texture == 1);
    CHECK(got.clearcoat->roughness_factor == 0.2f);
    CHECK(got.clearcoat->roughness_texture == 2);
    CHECK(got.clearcoat->normal_texture == 3);
    CHECK(got.clearcoat->normal_scale == 0.5f);
    REQUIRE(got.sheen.has_value());
    CHECK(got.sheen->color_factor.z == 0.3f);
    CHECK(got.sheen->color_texture == 4);
    CHECK(got.sheen->roughness_factor == 0.6f);
    CHECK(got.sheen->roughness_texture == 5);
    REQUIRE(got.anisotropy.has_value());
    CHECK(got.anisotropy->strength == 0.5f);
    CHECK(got.anisotropy->rotation == 1.25f);
    CHECK(got.anisotropy->texture == 6);
    REQUIRE(got.specular.has_value());
    CHECK(got.specular->factor == 0.7f);
    CHECK(got.specular->texture == 7);
    CHECK(got.specular->color_factor.y == 0.9f);
    CHECK(got.specular->color_texture == 8);
    REQUIRE(got.transmission.has_value());
    CHECK(got.transmission->factor == 1.0f);
    CHECK(got.transmission->texture == 9);
    REQUIRE(got.volume.has_value());
    CHECK(got.volume->thickness_factor == 0.2f);
    CHECK(got.volume->thickness_texture == 10);
    CHECK(got.volume->attenuation_distance == 0.5f);
    CHECK(got.volume->attenuation_color.x == 0.6f);
    REQUIRE(got.ior.has_value());
    CHECK(*got.ior == 1.45f);

    // The defaults survive, an infinite attenuation distance among them.
    REQUIRE(read.materials[1].volume.has_value());
    CHECK(std::isinf(read.materials[1].volume->attenuation_distance));
    CHECK(read.materials[1].volume->thickness_texture == assets::gltf_npos);
    CHECK_FALSE(read.materials[1].ior.has_value());

    const assets::gltf_material& bare = read.materials[2];
    CHECK(bare.double_sided);
    CHECK_FALSE(bare.clearcoat.has_value());
    CHECK_FALSE(bare.sheen.has_value());
    CHECK_FALSE(bare.anisotropy.has_value());
    CHECK_FALSE(bare.specular.has_value());
    CHECK_FALSE(bare.transmission.has_value());
    CHECK_FALSE(bare.volume.has_value());
    CHECK_FALSE(bare.ior.has_value());
}

TEST_CASE("cooked model: an earlier version reads without extensions, and a file that mixes versions is refused")
{
    // One plain material and nothing after it: the presence byte of its
    // extensions is the material's last, 26 bytes from the end (the empty
    // sections after the materials, the humanoid rig's empty count, the
    // face rig's absent byte and the strands' empty count).
    assets::gltf_document source;
    source.identity = "models/materials.glb";
    assets::gltf_material plain;
    plain.name = "plain";
    plain.double_sided = true;
    source.materials = {plain};
    const std::vector<std::byte> current = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    constexpr std::size_t version_at = 8;
    const std::size_t presence_at = current.size() - 26;
    REQUIRE(current[presence_at] == std::byte{0});
    REQUIRE(current[presence_at - 1] == std::byte{1}); // double_sided, the byte before it
    const auto with_version = [](std::vector<std::byte> bytes, uint32_t version)
    {
        std::memcpy(bytes.data() + version_at, &version, sizeof(version));
        return bytes;
    };
    std::vector<std::byte> without_presence = current;
    without_presence.erase(without_presence.begin() + static_cast<std::ptrdiff_t>(presence_at));
    const auto none = [](const std::string&) { return std::optional<assets::image>{}; };

    // Version 4: the same material, no extensions, and no humanoid or face
    // rig or strands after the animations.
    std::vector<std::byte> version_4 = without_presence;
    version_4.resize(version_4.size() - sizeof(uint32_t) - 1 - sizeof(uint32_t));
    const assets::gltf_document read =
        assets::read_cooked_model(as_text(with_version(version_4, 4)), "models/materials.glb", none);
    REQUIRE(read.materials.size() == 1);
    CHECK(read.materials[0].name == "plain");
    CHECK(read.materials[0].double_sided);
    CHECK_FALSE(read.materials[0].clearcoat.has_value());
    CHECK_FALSE(read.materials[0].ior.has_value());

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    // A version 4 header over later materials, later materials without the
    // byte, a version this build does not read, and a presence byte with an
    // unknown extension are refused.
    CHECK_THROWS_AS(assets::read_cooked_model(as_text(with_version(current, 4)), "models/materials.glb", none),
                    std::runtime_error);
    CHECK_THROWS_AS(assets::read_cooked_model(as_text(without_presence), "models/materials.glb", none),
                    std::runtime_error);
    CHECK_THROWS_AS(assets::read_cooked_model(
                        as_text(with_version(current, assets::cooked_model_version + 1)), "models/materials.glb", none),
                    std::runtime_error);
    std::vector<std::byte> unknown = current;
    unknown[presence_at] = std::byte{0x80};
    CHECK_THROWS_AS(assets::read_cooked_model(as_text(unknown), "models/materials.glb", none), std::runtime_error);
}
