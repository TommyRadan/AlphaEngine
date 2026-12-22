// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <set>
#include <string>

#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/upscaler_selection.hpp>

namespace re = rendering_engine;
namespace gpu = rendering_engine::gpu;

namespace
{
    // Every use FSR 2 asks of a format, on every format.
    gpu::texture_usage full_support(gpu::texture_format /*format*/)
    {
        return gpu::texture_usage_default | gpu::texture_usage_render_attachment | gpu::texture_usage_storage |
               gpu::texture_usage_storage_read | gpu::texture_usage_storage_atomic;
    }

    // Storage writes on every format, reads back only on the four-channel and single-channel formats, and no
    // atomics: what the Metal backend reports on a read-write tier 2 device.
    gpu::texture_usage tier2_like_support(gpu::texture_format format)
    {
        gpu::texture_usage usage = gpu::texture_usage_default | gpu::texture_usage_storage;
        switch (format)
        {
        case gpu::texture_format::rg16_float:
        case gpu::texture_format::rg8_unorm:
        case gpu::texture_format::rg32_float:
            break;
        default:
            usage |= gpu::texture_usage_storage_read;
            break;
        }
        return usage;
    }
} // namespace

TEST_CASE("upscaler: each quality preset names its render scale")
{
    CHECK(re::upscaler_quality_render_scale(re::upscaler_quality_mode::native) == 1.0f);
    CHECK(re::upscaler_quality_render_scale(re::upscaler_quality_mode::quality) == 0.67f);
    CHECK(re::upscaler_quality_render_scale(re::upscaler_quality_mode::balanced) == 0.59f);
    CHECK(re::upscaler_quality_render_scale(re::upscaler_quality_mode::performance) == 0.5f);
    CHECK(re::upscaler_quality_render_scale(re::upscaler_quality_mode::ultra_performance) == 0.33f);
}

TEST_CASE("upscaler: an explicit render scale wins over the quality preset")
{
    re::graphics_settings settings;
    CHECK(settings.render_scale == 0.0f);
    CHECK(settings.upscaler_quality == re::upscaler_quality_mode::native);
    CHECK(re::effective_render_scale(settings) == 1.0f);

    SUBCASE("a render scale of 0 follows the preset")
    {
        settings.upscaler_quality = re::upscaler_quality_mode::performance;
        CHECK(re::effective_render_scale(settings) == 0.5f);
        settings.upscaler_quality = re::upscaler_quality_mode::ultra_performance;
        CHECK(re::effective_render_scale(settings) == 0.33f);
    }

    SUBCASE("a set render scale is used as it is, whatever the preset")
    {
        settings.upscaler_quality = re::upscaler_quality_mode::performance;
        settings.render_scale = 0.8f;
        CHECK(re::effective_render_scale(settings) == 0.8f);
        settings.render_scale = 1.0f;
        settings.upscaler_quality = re::upscaler_quality_mode::ultra_performance;
        CHECK(re::effective_render_scale(settings) == 1.0f);
    }

    SUBCASE("a set render scale below the lowest is raised to it")
    {
        settings.render_scale = 0.1f;
        CHECK(re::effective_render_scale(settings) == re::graphics_settings::min_render_scale);
    }
}

TEST_CASE("upscaler: fsr 2 samples textures a level sharper than the display's footprint; taa unbiased")
{
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::fsr2, 1.0f) == doctest::Approx(-1.0f));
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::fsr2, 0.5f) == doctest::Approx(-2.0f));
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::fsr2, 0.67f) == doctest::Approx(std::log2(0.67f) - 1.0f));
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::fsr2, 0.33f) == doctest::Approx(-2.5995f).epsilon(0.001));
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::fsr2, 0.0f) == doctest::Approx(-1.0f));
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::taa, 1.0f) == 0.0f);
    CHECK(re::upscaler_mip_bias(re::upscaler_kind::taa, 0.5f) == 0.0f);
}

TEST_CASE("upscaler: fsr 2 writes nine formats as storage, reads three back and updates one with atomics")
{
    const auto needs = re::fsr2_format_needs();
    CHECK(needs.size() == 9);
    std::set<gpu::texture_format> formats;
    int reads = 0;
    int atomics = 0;
    for (const re::upscaler_format_need& need : needs)
    {
        formats.insert(need.format);
        CHECK((need.usage & gpu::texture_usage_storage) != 0);
        CHECK(!gpu::is_compressed_texture_format(need.format));
        CHECK(!gpu::is_depth_texture_format(need.format));
        CHECK(std::string{need.name}.size() > 0);
        reads += (need.usage & gpu::texture_usage_storage_read) != 0 ? 1 : 0;
        if ((need.usage & gpu::texture_usage_storage_atomic) != 0)
        {
            ++atomics;
            CHECK(need.format == gpu::texture_format::r32_uint);
        }
    }
    CHECK(formats.size() == needs.size());
    CHECK(reads == 3);
    CHECK(atomics == 1);
}

TEST_CASE("upscaler: a device runs fsr 2 only with compute and every format use it needs")
{
    CHECK(re::fsr2_device_problem(true, full_support).empty());
    CHECK(re::fsr2_device_problem(false, full_support) == "the device has no compute shaders");

    SUBCASE("a device without atomics or two-channel reads names what it lacks")
    {
        const std::string problem = re::fsr2_device_problem(true, tier2_like_support);
        CHECK(problem.find("r32_uint (storage atomics)") != std::string::npos);
        CHECK(problem.find("rg32_float (storage reads)") != std::string::npos);
        CHECK(problem.find("r16_float") == std::string::npos);
    }

    SUBCASE("a format with no storage use is named for storage first")
    {
        const std::string problem = re::fsr2_device_problem(
            true,
            [](gpu::texture_format format) -> gpu::texture_usage
            { return format == gpu::texture_format::rg8_unorm ? gpu::texture_usage_default : full_support(format); });
        CHECK(problem == "the device lacks texture uses FSR 2 needs: rg8_unorm (storage)");
        // The plan's entry names the lack without the device as its subject.
        CHECK(re::fsr2_format_lack(
                  [](gpu::texture_format format) -> gpu::texture_usage {
                      return format == gpu::texture_format::rg8_unorm ? gpu::texture_usage_default
                                                                      : full_support(format);
                  }) == "texture uses FSR 2 needs: rg8_unorm (storage)");
    }

    SUBCASE("no query at all lacks everything")
    {
        CHECK(!re::fsr2_device_problem(true, re::format_support_query{}).empty());
    }
}

TEST_CASE("upscaler: the selection falls back to taa, keeping the render scale, when fsr 2 cannot run")
{
    re::graphics_settings settings;

    SUBCASE("the default runs taa at native resolution, unbiased")
    {
        const re::upscaler_selection selection = re::select_upscaler(settings, {});
        CHECK(selection.upscaler == re::upscaler_kind::taa);
        CHECK(selection.render_scale == 1.0f);
        CHECK(selection.texture_mip_bias == 0.0f);
        CHECK(selection.fallback_reason.empty());
    }

    SUBCASE("taa upscales from the preset's scale and needs nothing of the device")
    {
        settings.upscaler_quality = re::upscaler_quality_mode::performance;
        const re::upscaler_selection selection =
            re::select_upscaler(settings, {.fsr2_built = false, .fsr2_device_problem = "no compute"});
        CHECK(selection.upscaler == re::upscaler_kind::taa);
        CHECK(selection.render_scale == 0.5f);
        CHECK(selection.texture_mip_bias == 0.0f);
        CHECK(selection.fallback_reason.empty());
    }

    SUBCASE("fsr 2 in a build without its passes falls back, saying so")
    {
        settings.upscaler = re::upscaler_kind::fsr2;
        settings.upscaler_quality = re::upscaler_quality_mode::quality;
        const re::upscaler_selection selection = re::select_upscaler(settings, {.fsr2_built = false});
        CHECK(selection.upscaler == re::upscaler_kind::taa);
        CHECK(selection.render_scale == 0.67f);
        CHECK(selection.texture_mip_bias == 0.0f);
        CHECK(selection.fallback_reason == "this build has no FSR 2 passes");
    }

    SUBCASE("fsr 2 on a device that cannot run it falls back with the device's reason")
    {
        settings.upscaler = re::upscaler_kind::fsr2;
        const re::upscaler_selection selection =
            re::select_upscaler(settings, {.fsr2_built = true, .fsr2_device_problem = "the device has no compute"});
        CHECK(selection.upscaler == re::upscaler_kind::taa);
        CHECK(selection.fallback_reason == "the device has no compute");
    }

    SUBCASE("fsr 2 runs where the build and the device have it, with its mip bias")
    {
        settings.upscaler = re::upscaler_kind::fsr2;
        settings.render_scale = 0.5f;
        settings.upscaler_quality = re::upscaler_quality_mode::quality;
        const re::upscaler_selection selection = re::select_upscaler(settings, {.fsr2_built = true});
        CHECK(selection.upscaler == re::upscaler_kind::fsr2);
        CHECK(selection.render_scale == 0.5f);
        CHECK(selection.texture_mip_bias == doctest::Approx(-2.0f));
        CHECK(selection.fallback_reason.empty());
    }
}
