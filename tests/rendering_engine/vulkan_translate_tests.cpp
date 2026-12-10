// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <initializer_list>

#include <rendering_engine/gpu/backend/vulkan/vk_barriers.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace vulkan = rendering_engine::gpu::backend::vulkan;
} // namespace

TEST_CASE("vulkan formats: the upscaler's data formats map to the Vulkan formats of the same layout")
{
    CHECK(vulkan::to_vk_format(gpu::texture_format::rg8_unorm) == VK_FORMAT_R8G8_UNORM);
    CHECK(vulkan::to_vk_format(gpu::texture_format::r16_float) == VK_FORMAT_R16_SFLOAT);
    CHECK(vulkan::to_vk_format(gpu::texture_format::r32_uint) == VK_FORMAT_R32_UINT);
    CHECK(vulkan::to_vk_format(gpu::texture_format::rg32_float) == VK_FORMAT_R32G32_SFLOAT);
    for (const gpu::texture_format format : {gpu::texture_format::rg8_unorm,
                                             gpu::texture_format::r16_float,
                                             gpu::texture_format::r32_uint,
                                             gpu::texture_format::rg32_float})
    {
        CHECK_FALSE(vulkan::is_depth_format(format));
        CHECK(vulkan::aspect_for_format(format) == VK_IMAGE_ASPECT_COLOR_BIT);
    }
}

TEST_CASE("vulkan formats: a storage format reads back through its storage image, and atomics follow their own bit")
{
    const gpu::texture_usage storage = vulkan::to_texture_usage(VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, false);
    CHECK((storage & gpu::texture_usage_storage) != 0u);
    CHECK((storage & gpu::texture_usage_storage_read) != 0u);
    CHECK((storage & gpu::texture_usage_storage_atomic) == 0u);

    const gpu::texture_usage atomic = vulkan::to_texture_usage(
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT, false);
    CHECK((atomic & gpu::texture_usage_storage_atomic) != 0u);

    const gpu::texture_usage sampled = vulkan::to_texture_usage(VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, false);
    CHECK((sampled &
           (gpu::texture_usage_storage | gpu::texture_usage_storage_read | gpu::texture_usage_storage_atomic)) == 0u);
}

TEST_CASE("vulkan formats: the extra storage uses add nothing to an image's usage flags")
{
    const VkImageUsageFlags plain = vulkan::to_vk_image_usage(gpu::texture_usage_storage, false);
    const VkImageUsageFlags with_uses = vulkan::to_vk_image_usage(
        gpu::texture_usage_storage | gpu::texture_usage_storage_read | gpu::texture_usage_storage_atomic, false);
    CHECK(plain == with_uses);
    CHECK((plain & VK_IMAGE_USAGE_STORAGE_BIT) != 0u);
}

TEST_CASE("vulkan formats: a shading rate image is an r8_uint attachment read in its own layout")
{
    CHECK(vulkan::to_vk_format(gpu::texture_format::r8_uint) == VK_FORMAT_R8_UINT);
    CHECK(gpu::texel_size_bytes(gpu::texture_format::r8_uint) == 1u);
    const VkImageUsageFlags usage =
        vulkan::to_vk_image_usage(gpu::texture_usage_storage | gpu::texture_usage_shading_rate, false);
    CHECK((usage & VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR) != 0u);
    CHECK((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0u);
    CHECK((vulkan::to_vk_image_usage(gpu::texture_usage_storage, false) &
           VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR) == 0u);

    CHECK(vulkan::state_layout(gpu::resource_state::shading_rate) ==
          VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
    const vulkan::vk_state_sync sync = vulkan::state_sync(gpu::resource_state::shading_rate);
    CHECK(sync.stages == VK_PIPELINE_STAGE_2_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR);
    CHECK(sync.access == VK_ACCESS_2_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR);
    CHECK_FALSE(gpu::is_write_state(gpu::resource_state::shading_rate));
}
