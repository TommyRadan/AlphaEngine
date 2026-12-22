// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>
#include <rendering_engine/passes/post/variable_rate_shading_pass.hpp>
#include <rendering_engine/variable_rate_shading.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace re = rendering_engine;
    namespace gpu = rendering_engine::gpu;

    constexpr uint32_t tile = 16;

    // A tile of @p luma at every pixel.
    std::vector<float> flat(float luma)
    {
        return std::vector<float>(static_cast<size_t>(tile) * tile, luma);
    }

    // A tile whose luminance steps by @p step from each column to the next,
    // the rows alike.
    std::vector<float> ramp_across(float step)
    {
        std::vector<float> luma(static_cast<size_t>(tile) * tile);
        for (uint32_t y = 0; y < tile; ++y)
        {
            for (uint32_t x = 0; x < tile; ++x)
            {
                luma[static_cast<size_t>(y) * tile + x] = 0.2f + step * static_cast<float>(x);
            }
        }
        return luma;
    }
} // namespace

TEST_CASE("variable-rate shading: a flat tile shades coarsest, a busy one at full rate")
{
    re::vrs_classification settings;
    settings.allow_4x4 = true;
    CHECK(re::classify_shading_rate_tile(flat(0.5f), tile, tile, 0.0f, settings) == gpu::shading_rate::r4x4);
    settings.allow_4x4 = false;
    CHECK(re::classify_shading_rate_tile(flat(0.5f), tile, tile, 0.0f, settings) == gpu::shading_rate::r2x2);

    // A checkerboard of strong contrast: every step is above the threshold.
    std::vector<float> checker(static_cast<size_t>(tile) * tile);
    for (uint32_t y = 0; y < tile; ++y)
    {
        for (uint32_t x = 0; x < tile; ++x)
        {
            checker[static_cast<size_t>(y) * tile + x] = ((x + y) & 1u) != 0u ? 0.9f : 0.1f;
        }
    }
    CHECK(re::classify_shading_rate_tile(checker, tile, tile, 0.0f, settings) == gpu::shading_rate::r1x1);
}

TEST_CASE("variable-rate shading: each axis is held to its own steps")
{
    re::vrs_classification settings;
    // Steps across, none down: full rate across, half rate down.
    CHECK(re::classify_shading_rate_tile(ramp_across(0.05f), tile, tile, 0.0f, settings) == gpu::shading_rate::r1x2);
    // The same tile turned: half rate across, full rate down.
    std::vector<float> turned(static_cast<size_t>(tile) * tile);
    const std::vector<float> across = ramp_across(0.05f);
    for (uint32_t y = 0; y < tile; ++y)
    {
        for (uint32_t x = 0; x < tile; ++x)
        {
            turned[static_cast<size_t>(x) * tile + y] = across[static_cast<size_t>(y) * tile + x];
        }
    }
    CHECK(re::classify_shading_rate_tile(turned, tile, tile, 0.0f, settings) == gpu::shading_rate::r2x1);
    // With the 4x rates, the axis without steps quarters, but 1x4 is no
    // rate, so it stays at 1x2.
    settings.allow_4x4 = true;
    CHECK(re::classify_shading_rate_tile(ramp_across(0.05f), tile, tile, 0.0f, settings) == gpu::shading_rate::r1x2);
}

TEST_CASE("variable-rate shading: motion lowers the rate where a still picture would keep it")
{
    re::vrs_classification settings;
    // A gentle gradient, a step of 0.05 a pixel: above the threshold at rest.
    const std::vector<float> gradient = ramp_across(0.05f);
    CHECK(re::classify_shading_rate_tile(gradient, tile, tile, 0.0f, settings) == gpu::shading_rate::r1x2);
    // Moving fast enough, the threshold passes it and the tile coarsens.
    const float fast = (0.05f / settings.contrast_threshold - 1.0f) / settings.motion_scale + 1.0f;
    CHECK(re::classify_shading_rate_tile(gradient, tile, tile, fast, settings) == gpu::shading_rate::r2x2);
    // Motion never raises the rate.
    CHECK(re::classify_shading_rate_tile(flat(0.3f), tile, tile, -5.0f, settings) == gpu::shading_rate::r2x2);
}

TEST_CASE("variable-rate shading: a tile at the edge measures the pixels it has, and an empty one is full rate")
{
    re::vrs_classification settings;
    const std::vector<float> corner(5u * 3u, 0.4f);
    CHECK(re::classify_shading_rate_tile(corner, 5, 3, 0.0f, settings) == gpu::shading_rate::r2x2);
    CHECK(re::classify_shading_rate_tile({}, 0, 0, 0.0f, settings) == gpu::shading_rate::r1x1);
    const std::vector<float> short_data(4, 0.4f);
    CHECK(re::classify_shading_rate_tile(short_data, 5, 3, 0.0f, settings) == gpu::shading_rate::r1x1);
}

TEST_CASE("variable-rate shading: the luminance is compressed into [0, 1] and black is 0")
{
    CHECK(re::vrs_perceptual_luma(0.0f, 0.0f, 0.0f) == 0.0f);
    CHECK(re::vrs_perceptual_luma(1.0f, 1.0f, 1.0f) == doctest::Approx(std::sqrt(0.5f)));
    CHECK(re::vrs_perceptual_luma(1000.0f, 1000.0f, 1000.0f) < 1.0f);
    CHECK(re::vrs_perceptual_luma(-1.0f, -1.0f, -1.0f) == 0.0f);
    // Brighter is more, in order.
    CHECK(re::vrs_perceptual_luma(0.2f, 0.2f, 0.2f) < re::vrs_perceptual_luma(0.4f, 0.4f, 0.4f));
}

TEST_CASE("variable-rate shading: the parameter block, the buffer's words and the overlay's colours")
{
    re::vrs_classification settings;
    settings.contrast_threshold = 0.05f;
    settings.motion_scale = 0.5f;
    settings.allow_4x4 = true;
    const auto params = re::pack_vrs_params(16, 1920, 1080, settings, true);
    CHECK(params[0] == 16.0f);
    CHECK(params[1] == 1920.0f);
    CHECK(params[2] == 1080.0f);
    CHECK(params[3] == 120.0f);
    CHECK(params[4] == 68.0f);
    CHECK(params[5] == 0.05f);
    CHECK(params[6] == 0.5f);
    CHECK(params[7] == 1.0f);
    CHECK(params[8] == 1.0f);
    CHECK(re::pack_vrs_params(16, 1920, 1080, re::vrs_classification{}, false)[8] == 0.0f);

    CHECK(re::vrs_rate_words(0) == 0u);
    CHECK(re::vrs_rate_words(1) == 1u);
    CHECK(re::vrs_rate_words(120u * 68u) == 2040u);

    CHECK(re::vrs_overlay_color(gpu::shading_rate::r1x1)[3] == 0.0f);
    const auto half = re::vrs_overlay_color(gpu::shading_rate::r2x1);
    const auto quarter = re::vrs_overlay_color(gpu::shading_rate::r2x2);
    const auto sixteenth = re::vrs_overlay_color(gpu::shading_rate::r4x4);
    CHECK(half[3] > 0.0f);
    CHECK(half[1] > quarter[1]);
    CHECK(quarter[1] > sixteenth[1]);
    CHECK(sixteenth[3] > half[3]);
}

TEST_CASE("variable-rate shading: without a shading rate image the pass builds nothing and never runs")
{
    gpu::backend::null::null_device device;
    REQUIRE_FALSE(device.features().shading_rate_image);
    re::variable_rate_shading_pass pass{device, re::vrs_classification{}};
    CHECK_FALSE(pass.supported());
    CHECK(std::string{pass.name()} == re::builtin_passes::variable_rate_shading);
    re::variable_rate_shading_overlay_pass overlay{device, pass};
    CHECK(std::string{overlay.name()} == re::builtin_passes::variable_rate_shading_overlay);
}

TEST_CASE("variable-rate shading: the classification and the overlay compile to SPIR-V and DXIL" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    for (const gpu::shader_target target : {gpu::shader_target::spirv, gpu::shader_target::dxil})
    {
        CAPTURE(static_cast<int>(target));
        CHECK_FALSE(
            gpu::compile_library_shader("passes/variable_rate_shading.hlsl", gpu::shader_stage::compute, {}, target)
                .empty());
        CHECK_FALSE(gpu::compile_library_shader(
                        "passes/variable_rate_shading_overlay.hlsl", gpu::shader_stage::fragment, {}, target)
                        .empty());
    }
}

TEST_CASE("variable-rate shading: the rate buffer's texels unpack four to a word, low byte first")
{
    const std::vector<uint32_t> words{0x0a050401u, 0x00000006u};
    CHECK(re::vrs_unpack_rate(words, 0) == gpu::shading_rate::r1x2);
    CHECK(re::vrs_unpack_rate(words, 1) == gpu::shading_rate::r2x1);
    CHECK(re::vrs_unpack_rate(words, 2) == gpu::shading_rate::r2x2);
    CHECK(re::vrs_unpack_rate(words, 3) == gpu::shading_rate::r4x4);
    CHECK(re::vrs_unpack_rate(words, 4) == gpu::shading_rate::r2x4);
    CHECK(re::vrs_unpack_rate(words, 5) == gpu::shading_rate::r1x1);
    CHECK(re::vrs_unpack_rate(words, 8) == gpu::shading_rate::r1x1);
}

TEST_CASE("variable-rate shading: the rate map takes each column's and row's finest rate")
{
    // A 3x2 grid of tiles, row by row:
    //   4x4  2x4  4x2
    //   4x4  1x1  4x4
    std::vector<uint8_t> texels{0x0a, 0x06, 0x09, 0x0a, 0x00, 0x0a};
    std::vector<uint32_t> words(re::vrs_rate_words(static_cast<uint32_t>(texels.size())), 0u);
    for (size_t i = 0; i < texels.size(); ++i)
    {
        words[i / 4] |= static_cast<uint32_t>(texels[i]) << ((i % 4) * 8);
    }
    const gpu::rasterization_rate_map map = re::vrs_rasterization_rate_map(words, 3, 2, 48, 32);
    CHECK(map.screen_width == 48);
    CHECK(map.screen_height == 32);
    // Columns: min width of {4,4}, {2,1}, {4,4}.
    CHECK(map.columns == std::vector<float>{0.25f, 1.0f, 0.25f});
    // Rows: min height of {4,4,2}, {4,1,4}.
    CHECK(map.rows == std::vector<float>{0.5f, 1.0f});
    CHECK(gpu::rasterization_rate_map_valid(map));
}

TEST_CASE("variable-rate shading: a flat image's rate map is coarse everywhere, and an empty screen has none")
{
    std::vector<uint32_t> words(re::vrs_rate_words(4), 0x0a0a0a0au);
    const gpu::rasterization_rate_map flat = re::vrs_rasterization_rate_map(words, 2, 2, 32, 32);
    CHECK(flat.columns == std::vector<float>{0.25f, 0.25f});
    CHECK(flat.rows == std::vector<float>{0.25f, 0.25f});

    // Missing words read as full rate, never coarser than asked.
    const gpu::rasterization_rate_map short_buffer = re::vrs_rasterization_rate_map({}, 2, 1, 32, 16);
    CHECK(short_buffer.columns == std::vector<float>{1.0f, 1.0f});

    const gpu::rasterization_rate_map empty = re::vrs_rasterization_rate_map(words, 0, 2, 32, 32);
    CHECK_FALSE(gpu::rasterization_rate_map_valid(empty));
    CHECK(empty.columns.empty());
}

TEST_CASE("variable-rate shading: the resolve's mapping is the width, then the columns, then the rows")
{
    gpu::rasterization_rate_layout layout;
    layout.physical_width = 3;
    layout.physical_height = 2;
    layout.physical_x = {0.5f, 0.75f, 1.0f, 2.5f};
    layout.physical_y = {0.5f, 1.5f};
    const std::vector<float> mapping = re::pack_rate_map_mapping(layout);
    CHECK(mapping == std::vector<float>{4.0f, 0.5f, 0.75f, 1.0f, 2.5f, 0.5f, 1.5f});

    CHECK(re::pack_rate_map_mapping(gpu::rasterization_rate_layout{}).empty());
}

TEST_CASE("variable-rate shading: without rate maps the pass maps nothing")
{
    gpu::backend::null::null_device device;
    REQUIRE_FALSE(device.features().rasterization_rate_map);
    re::variable_rate_shading_pass pass{device, re::vrs_classification{}};
    CHECK_FALSE(pass.uses_rate_maps());
}

TEST_CASE("variable-rate shading: the rate map's resolve compiles to SPIR-V and DXIL" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    for (const gpu::shader_target target : {gpu::shader_target::spirv, gpu::shader_target::dxil})
    {
        CAPTURE(static_cast<int>(target));
        CHECK_FALSE(gpu::compile_library_shader(
                        "passes/rasterization_rate_resolve.hlsl", gpu::shader_stage::fragment, {}, target)
                        .empty());
    }
}
