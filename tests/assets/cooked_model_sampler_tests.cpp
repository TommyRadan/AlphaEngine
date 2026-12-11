// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/texture_sampler.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

// A cooked model keeps each texture's sampler, and an earlier version, which
// has none, reads its textures with the default.

namespace
{
    std::string_view as_text(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    std::optional<assets::image> no_image(const std::string&)
    {
        return std::nullopt;
    }

    // A sampler unlike the default in every field.
    assets::texture_sampler pixelated_clamp()
    {
        assets::texture_sampler sampler;
        sampler.wrap_u = assets::texture_wrap::clamp_to_edge;
        sampler.wrap_v = assets::texture_wrap::mirrored_repeat;
        sampler.mag_filter = assets::texture_filter::nearest;
        sampler.min_filter = assets::texture_filter::nearest;
        sampler.mip_filter = assets::texture_mip_filter::none;
        return sampler;
    }
} // namespace

TEST_CASE("cooked model: each texture keeps its sampler")
{
    assets::gltf_document source;
    source.identity = "models/samplers.glb";
    assets::gltf_texture plain;
    plain.space = assets::color_space::linear;
    assets::gltf_texture clamped;
    clamped.sampler = pixelated_clamp();
    assets::gltf_texture nearest_mips;
    nearest_mips.sampler.wrap_v = assets::texture_wrap::clamp_to_edge;
    nearest_mips.sampler.mip_filter = assets::texture_mip_filter::nearest;
    source.textures = {plain, clamped, nearest_mips};

    const std::vector<std::byte> bytes = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    const assets::gltf_document read = assets::read_cooked_model(as_text(bytes), "models/samplers.glb", no_image);
    REQUIRE(read.textures.size() == 3);
    CHECK(read.textures[0].sampler == assets::texture_sampler{});
    CHECK(read.textures[0].space == assets::color_space::linear);
    CHECK(read.textures[1].sampler == pixelated_clamp());
    CHECK(read.textures[2].sampler == nearest_mips.sampler);
    CHECK(read.textures[2].image == assets::gltf_npos);
}

TEST_CASE("cooked model: a version without samplers reads its textures with the default, and an unknown one is refused")
{
    // One texture and nothing after it: its sampler is the texture's last
    // five bytes, 21 bytes from the end (the empty image, skin and animation
    // sections after the textures, the humanoid rig's empty count, the face
    // rig's absent byte and the strands' empty count).
    assets::gltf_document source;
    source.identity = "models/samplers.glb";
    assets::gltf_texture clamped;
    clamped.space = assets::color_space::linear;
    clamped.sampler = pixelated_clamp();
    source.textures = {clamped};
    const std::vector<std::byte> current = assets::write_cooked_model(source, core::os::utf8_path("/content"));
    constexpr std::size_t version_at = 8;
    constexpr std::size_t sampler_size = 5;
    const std::size_t sampler_at = current.size() - 21 - sampler_size;
    REQUIRE(current[sampler_at] == std::byte{1});     // clamp_to_edge
    REQUIRE(current[sampler_at + 1] == std::byte{2}); // mirrored_repeat
    REQUIRE(current[sampler_at - 1] == std::byte{static_cast<uint8_t>(assets::color_space::linear)});

    // Version 5: the same texture without its sampler, and no humanoid or
    // face rig or strands after the animations.
    std::vector<std::byte> version_5 = current;
    version_5.resize(version_5.size() - sizeof(uint32_t) - 1 - sizeof(uint32_t));
    version_5.erase(version_5.begin() + static_cast<std::ptrdiff_t>(sampler_at),
                    version_5.begin() + static_cast<std::ptrdiff_t>(sampler_at + sampler_size));
    const uint32_t five = 5;
    std::memcpy(version_5.data() + version_at, &five, sizeof(five));
    const assets::gltf_document read = assets::read_cooked_model(as_text(version_5), "models/samplers.glb", no_image);
    REQUIRE(read.textures.size() == 1);
    CHECK(read.textures[0].space == assets::color_space::linear);
    CHECK(read.textures[0].sampler == assets::texture_sampler{});

    // A wrap mode or a filter this build does not know is refused.
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    for (std::size_t field = 0; field < sampler_size; ++field)
    {
        CAPTURE(field);
        std::vector<std::byte> unknown = current;
        unknown[sampler_at + field] = std::byte{3};
        CHECK_THROWS_AS(assets::read_cooked_model(as_text(unknown), "models/samplers.glb", no_image),
                        std::runtime_error);
    }
}
