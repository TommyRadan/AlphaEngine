// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include <alpha/config.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_pipeline_variants.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace vulkan = rendering_engine::gpu::backend::vulkan;

    // A shader-module handle that reads as valid; nothing here creates a
    // device, so it names no module.
    gpu::shader_module some_module()
    {
        gpu::shader_module module{};
        module.id = 1;
        return module;
    }

    vulkan::vk_rendering_formats hdr_with_depth()
    {
        vulkan::vk_rendering_formats formats{};
        formats.color[0] = VK_FORMAT_R16G16B16A16_SFLOAT;
        formats.color_count = 1;
        formats.depth = VK_FORMAT_X8_D24_UNORM_PACK32;
        return formats;
    }
} // namespace

TEST_CASE("pipeline formats: a target's formats ignore its extent, so a resized target keeps them")
{
    const gpu::render_target_descriptor small = gpu::render_target_descriptor::single_color(
        gpu::texture_format::rgba16_float, 640, 360, true, gpu::texture_format::depth24);
    const gpu::render_target_descriptor large = gpu::render_target_descriptor::single_color(
        gpu::texture_format::rgba16_float, 1920, 1080, true, gpu::texture_format::depth24);
    CHECK(gpu::same_attachment_formats(gpu::attachment_formats::of(small, true),
                                       gpu::attachment_formats::of(large, true)));
    CHECK(gpu::same_attachment_formats(
        gpu::attachment_formats::of(small, true),
        gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float, true, gpu::texture_format::depth24)));
}

TEST_CASE("pipeline formats: every cascade or cube face of one shadow map shares one set")
{
    gpu::render_target_descriptor face =
        gpu::render_target_descriptor::depth_only(gpu::texture_format::depth32_float, 1024, 1024);
    face.dimension = gpu::texture_dimension::cube;
    std::vector<gpu::attachment_formats> sets;
    for (uint32_t layer = 0; layer < 6; ++layer)
    {
        face.depth.layer = layer;
        sets.push_back(gpu::attachment_formats::of(face, true));
    }
    for (const gpu::attachment_formats& set : sets)
    {
        CHECK(
            gpu::same_attachment_formats(set, gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)));
    }
}

TEST_CASE("pipeline formats: a pass without depth renders into a set without it")
{
    const gpu::render_target_descriptor target = gpu::render_target_descriptor::single_color(
        gpu::texture_format::rgba16_float, 64, 64, true, gpu::texture_format::depth24);
    const gpu::attachment_formats without = gpu::attachment_formats::of(target, false);
    CHECK_FALSE(without.has_depth);
    CHECK(gpu::same_attachment_formats(without,
                                       gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)));
    CHECK_FALSE(gpu::same_attachment_formats(without, gpu::attachment_formats::of(target, true)));
}

TEST_CASE("pipeline formats: equality looks only at what a pipeline compiles against")
{
    gpu::attachment_formats a = gpu::attachment_formats::single_color(gpu::texture_format::rgba8_unorm);
    gpu::attachment_formats b = a;
    // Entries past the colour count and the depth format of a set without
    // depth do not count.
    b.color[3] = gpu::texture_format::rgba32_float;
    b.depth = gpu::texture_format::depth32_float;
    CHECK(gpu::same_attachment_formats(a, b));

    b = a;
    b.color[0] = gpu::texture_format::rgba16_float;
    CHECK_FALSE(gpu::same_attachment_formats(a, b));
    b = a;
    b.sample_count = 4;
    CHECK_FALSE(gpu::same_attachment_formats(a, b));
    b = a;
    b.has_depth = true;
    CHECK_FALSE(gpu::same_attachment_formats(a, b));

    // The backbuffer's colour format is the device's choice, so it never
    // takes part; whether the set is the backbuffer does.
    gpu::attachment_formats window = gpu::attachment_formats::backbuffer(false);
    gpu::attachment_formats other_window = window;
    other_window.color[0] = gpu::texture_format::rgba16_float;
    CHECK(gpu::same_attachment_formats(window, other_window));
    CHECK_FALSE(gpu::same_attachment_formats(window, a));
    CHECK_FALSE(gpu::same_attachment_formats(window, gpu::attachment_formats::backbuffer(true)));
}

TEST_CASE("pipeline formats: the pre-warm list compiles shading pipelines for colour sets and depth-only ones for "
          "depth-only sets")
{
    gpu::pipeline_descriptor shading{};
    shading.vertex_shader = some_module();
    shading.fragment_shader = some_module();
    gpu::pipeline_descriptor depth_only = shading;
    depth_only.fragment_shader = {};

    const gpu::attachment_formats scene =
        gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float, true, gpu::texture_format::depth24);
    const gpu::attachment_formats prepass = gpu::attachment_formats::depth_only(gpu::texture_format::depth24);
    CHECK(gpu::pipeline_prewarms_for(shading, scene));
    CHECK(gpu::pipeline_prewarms_for(shading, gpu::attachment_formats::backbuffer(false)));
    CHECK_FALSE(gpu::pipeline_prewarms_for(shading, prepass));
    CHECK(gpu::pipeline_prewarms_for(depth_only, prepass));
    CHECK_FALSE(gpu::pipeline_prewarms_for(depth_only, scene));

    // Another sample count is another set.
    gpu::attachment_formats multisampled = scene;
    multisampled.sample_count = 4;
    CHECK_FALSE(gpu::pipeline_prewarms_for(shading, multisampled));

    // A pipeline that names its own formats is compiled for those alone.
    gpu::pipeline_descriptor named = shading;
    named.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba8_unorm)};
    CHECK_FALSE(gpu::pipeline_prewarms_for(named, scene));
}

TEST_CASE("pipeline formats: a variant table adds each set of formats once")
{
    vulkan::vk_graphics_variant_table table;
    bool added = false;
    vulkan::vk_graphics_variant* first = table.find_or_add(hdr_with_depth(), added);
    REQUIRE(first != nullptr);
    CHECK(added);
    CHECK(table.find_or_add(hdr_with_depth(), added) == first);
    CHECK_FALSE(added);
    CHECK(table.find(hdr_with_depth()) == first);

    vulkan::vk_rendering_formats without_depth = hdr_with_depth();
    without_depth.depth = VK_FORMAT_UNDEFINED;
    CHECK(table.find(without_depth) == nullptr);
    vulkan::vk_graphics_variant* second = table.find_or_add(without_depth, added);
    CHECK(added);
    CHECK(second != first);
    CHECK(table.count.load() == 2);
    CHECK_FALSE(first->ready.load());
}

TEST_CASE("pipeline formats: a full variant table refuses another set")
{
    vulkan::vk_graphics_variant_table table;
    bool added = false;
    for (uint32_t i = 0; i < vulkan::vk_graphics_variant_table::capacity; ++i)
    {
        vulkan::vk_rendering_formats formats{};
        formats.color_count = 1;
        formats.color[0] = static_cast<VkFormat>(VK_FORMAT_R8_UNORM + i);
        REQUIRE(table.find_or_add(formats, added) != nullptr);
    }
    vulkan::vk_rendering_formats one_more = hdr_with_depth();
    CHECK(table.find_or_add(one_more, added) == nullptr);
    CHECK_FALSE(added);
}

TEST_CASE("pipeline formats: threads that add the same formats at once share one variant" *
          doctest::skip(!alpha::config::threads))
{
    vulkan::vk_graphics_variant_table table;
    constexpr int thread_count = 8;
    std::vector<vulkan::vk_graphics_variant*> found(thread_count, nullptr);
    std::vector<int> added(thread_count, 0);
    std::vector<std::thread> threads;
    for (int t = 0; t < thread_count; ++t)
    {
        threads.emplace_back(
            [&, t]
            {
                bool was_added = false;
                found[t] = table.find_or_add(hdr_with_depth(), was_added);
                added[t] = was_added ? 1 : 0;
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    int added_total = 0;
    for (int t = 0; t < thread_count; ++t)
    {
        CHECK(found[t] == found[0]);
        added_total += added[t];
    }
    CHECK(added_total == 1);
    CHECK(table.count.load() == 1);
}

TEST_CASE("pipeline formats: the two-channel half-float format is a four-byte colour format")
{
    CHECK(gpu::texel_size_bytes(gpu::texture_format::rg16_float) == 4);
    CHECK_FALSE(gpu::is_depth_texture_format(gpu::texture_format::rg16_float));
    CHECK_FALSE(gpu::is_compressed_texture_format(gpu::texture_format::rg16_float));
    CHECK(gpu::texture_image_bytes(gpu::texture_format::rg16_float, 640, 360) == size_t{640} * 360 * 4);
}

TEST_CASE("pipeline formats: the single-channel float format is a four-byte colour format")
{
    CHECK(gpu::texel_size_bytes(gpu::texture_format::r32_float) == 4);
    CHECK_FALSE(gpu::is_depth_texture_format(gpu::texture_format::r32_float));
    CHECK_FALSE(gpu::is_compressed_texture_format(gpu::texture_format::r32_float));
    CHECK(gpu::texture_image_bytes(gpu::texture_format::r32_float, 640, 360) == size_t{640} * 360 * 4);
}

TEST_CASE("pipeline formats: the upscaler's data formats are uncompressed colour formats of their channels' size")
{
    struct expected_size
    {
        gpu::texture_format format;
        uint32_t bytes;
    };
    const expected_size formats[] = {
        {gpu::texture_format::rg8_unorm, 2},
        {gpu::texture_format::r16_float, 2},
        {gpu::texture_format::r32_uint, 4},
        {gpu::texture_format::rg32_float, 8},
    };
    for (const expected_size& expected : formats)
    {
        CAPTURE(static_cast<int>(expected.format));
        CHECK(gpu::texel_size_bytes(expected.format) == expected.bytes);
        CHECK(gpu::texture_block_extent(expected.format) == 1);
        CHECK_FALSE(gpu::is_depth_texture_format(expected.format));
        CHECK_FALSE(gpu::is_compressed_texture_format(expected.format));
        CHECK(gpu::texture_image_bytes(expected.format, 640, 360) == size_t{640} * 360 * expected.bytes);
    }
}

TEST_CASE("pipeline formats: reading back and atomics are storage uses apart from the creation flags")
{
    const gpu::texture_usage creation = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment |
                                        gpu::texture_usage_storage | gpu::texture_usage_copy_src |
                                        gpu::texture_usage_copy_dst;
    CHECK((creation & gpu::texture_usage_storage_read) == 0u);
    CHECK((creation & gpu::texture_usage_storage_atomic) == 0u);
    CHECK(gpu::texture_usage_storage_read != gpu::texture_usage_storage_atomic);
}
