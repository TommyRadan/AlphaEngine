// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/virtual_texture.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <rendering_engine/resources/virtual_texture_residency.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    rendering_engine::virtual_texturing_settings small_atlas()
    {
        rendering_engine::virtual_texturing_settings settings;
        settings.atlas_pages = 4;
        settings.uploads_per_frame = 64;
        settings.max_pending_reads = 64;
        return settings;
    }
} // namespace

TEST_CASE("virtual texture: an image held in memory streams the pages its feedback asks for")
{
    rendering_engine::gpu::backend::null::null_device device;
    rendering_engine::virtual_texture_system system;
    system.init(device, nullptr, small_atlas());

    // 64x64 texels in pages of 16: levels of 4, 2 and 1 pages across.
    const assets::image image{64, 64, assets::color{200, 100, 50, 255}};
    std::shared_ptr<rendering_engine::virtual_texture> texture =
        system.create_from_image(image, assets::color_space::srgb, 16, 2, "test");
    REQUIRE(texture != nullptr);
    REQUIRE(texture->id().has_value());
    CHECK(texture->layout().level_count == 3);
    REQUIRE(texture->page_table() != nullptr);
    CHECK(texture->page_table()->width == 4);
    REQUIRE(texture->atlas() != nullptr);
    CHECK(texture->atlas()->width == 4 * 20);
    CHECK(texture->layout_vector().z == 4.0f);
    CHECK(texture->layout_vector().w == 3.0f);
    CHECK(texture->pages_vector().x == 16.0f);
    CHECK(texture->pages_vector().z == doctest::Approx(1.0f / 80.0f));
    CHECK(texture->pages_vector().w == 1.0f);
    CHECK(system.find(texture->page_table().get()) == texture.get());

    // Feedback asking for a level-0 page brings its ancestors in first, a
    // level per frame, and then the page itself.
    const std::vector<std::uint32_t> feedback{rendering_engine::encode_virtual_feedback(*texture->id(), {0, 3, 1}),
                                              rendering_engine::encode_virtual_feedback(*texture->id(), {0, 3, 1})};
    for (std::uint64_t frame = 1; frame <= 8; ++frame)
    {
        system.update(feedback, frame);
    }
    CHECK(system.stats().residency.resident_pages == 3);
    CHECK(system.stats().requested_pages == 1);

    // Letting the texture go frees its pages and its id.
    const rendering_engine::texture_asset* table = texture->page_table().get();
    std::shared_ptr<rendering_engine::virtual_texture> held = texture;
    CHECK(system.find(table) == held.get());
    held.reset();
    CHECK(system.find(table) == texture.get());
    system.quit();
    CHECK_FALSE(texture->id().has_value());
    CHECK(system.find(table) == nullptr);
}

TEST_CASE("virtual texture: a texture let go gives its id back")
{
    rendering_engine::gpu::backend::null::null_device device;
    rendering_engine::virtual_texture_system system;
    system.init(device, nullptr, small_atlas());
    const assets::image image{64, 64, assets::color{0, 0, 0, 255}};
    auto texture = system.create_from_image(image, assets::color_space::srgb, 16, 2, "first");
    REQUIRE(texture != nullptr);
    const std::uint32_t id = *texture->id();
    system.update({}, 1);
    system.update({}, 2);
    CHECK(system.stats().residency.resident_pages == 1);
    texture.reset();
    CHECK_FALSE(system.any());
    CHECK(system.stats().residency.resident_pages == 0);
    const auto again = system.create_from_image(image, assets::color_space::srgb, 16, 2, "again");
    REQUIRE(again != nullptr);
    CHECK(again->id() == std::optional<std::uint32_t>{id});
}

TEST_CASE("virtual texture: textures whose pages differ from the atlas's are refused")
{
    rendering_engine::gpu::backend::null::null_device device;
    rendering_engine::virtual_texture_system system;
    system.init(device, nullptr, small_atlas());
    const assets::image image{64, 64, assets::color{0, 0, 0, 255}};
    const auto first = system.create_from_image(image, assets::color_space::srgb, 16, 2, "first");
    REQUIRE(first != nullptr);
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        const auto second = system.create_from_image(image, assets::color_space::linear, 32, 2, "second");
        CHECK(second == nullptr);
    }
    const auto third = system.create_from_image(image, assets::color_space::linear, 16, 2, "third");
    REQUIRE(third != nullptr);
    CHECK(third->id() != first->id());
    CHECK(third->pages_vector().w == 0.0f);
}

TEST_CASE("virtual texture: with virtual texturing off nothing is made")
{
    rendering_engine::gpu::backend::null::null_device device;
    rendering_engine::virtual_texture_system system;
    rendering_engine::virtual_texturing_settings settings = small_atlas();
    settings.enabled = false;
    system.init(device, nullptr, settings);
    const assets::image image{64, 64, assets::color{0, 0, 0, 255}};
    CHECK(system.create_from_image(image, assets::color_space::srgb, 16, 2, "off") == nullptr);
}
