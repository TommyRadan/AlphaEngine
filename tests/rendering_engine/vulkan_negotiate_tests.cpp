// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>

namespace
{
    namespace vulkan = rendering_engine::gpu::backend::vulkan;

    VkSurfaceFormatKHR nonlinear(VkFormat format)
    {
        return VkSurfaceFormatKHR{format, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    }

    // A pool chain under the descriptor allocator's strategy, with each
    // pool holding @c capacity sets: the newest pool first, then each
    // older pool that has not refused since a set was freed to it, and
    // a new pool only when every one refuses. Returns the pool index.
    struct simulated_chain
    {
        uint32_t capacity{4};
        vulkan::descriptor_pool_occupancy occupancy;

        uint32_t allocate()
        {
            for (uint32_t index = occupancy.pool_count(); index-- > 0;)
            {
                if (!occupancy.may_allocate(index))
                {
                    continue;
                }
                if (occupancy.live_sets(index) < capacity)
                {
                    occupancy.on_allocated(index);
                    return index;
                }
                occupancy.on_refused(index);
            }
            const uint32_t fresh = occupancy.add_pool();
            occupancy.on_allocated(fresh);
            return fresh;
        }
    };
} // namespace

TEST_CASE("vulkan swapchain: the surface format prefers UNORM in the sRGB-nonlinear colour space")
{
    SUBCASE("B8G8R8A8 or R8G8B8A8 UNORM wins over an sRGB format offered first")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_B8G8R8A8_SRGB),
                                                      nonlinear(VK_FORMAT_R8G8B8A8_UNORM)};
        const VkSurfaceFormatKHR chosen = vulkan::select_surface_format(offered);
        CHECK(chosen.format == VK_FORMAT_R8G8B8A8_UNORM);
        CHECK(chosen.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    }

    SUBCASE("another UNORM layout wins over sRGB when neither 8-bit one is offered")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_B8G8R8A8_SRGB),
                                                      nonlinear(VK_FORMAT_A2B10G10R10_UNORM_PACK32)};
        CHECK(vulkan::select_surface_format(offered).format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    }

    SUBCASE("a UNORM format in another colour space does not count")
    {
        const std::vector<VkSurfaceFormatKHR> offered{
            VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT},
            nonlinear(VK_FORMAT_R8G8B8A8_SRGB)};
        const VkSurfaceFormatKHR chosen = vulkan::select_surface_format(offered);
        CHECK(chosen.format == VK_FORMAT_R8G8B8A8_SRGB);
        CHECK(vulkan::is_srgb_format(chosen.format));
    }

    SUBCASE("an empty or undefined list leaves the choice to the engine")
    {
        CHECK(vulkan::select_surface_format({}).format == VK_FORMAT_B8G8R8A8_UNORM);
        const std::vector<VkSurfaceFormatKHR> undefined{nonlinear(VK_FORMAT_UNDEFINED)};
        CHECK(vulkan::select_surface_format(undefined).format == VK_FORMAT_B8G8R8A8_UNORM);
    }

    SUBCASE("nothing usable falls back to the first offered")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_R16G16B16A16_SFLOAT)};
        CHECK(vulkan::select_surface_format(offered).format == VK_FORMAT_R16G16B16A16_SFLOAT);
    }
}

TEST_CASE("vulkan swapchain: an HDR encoding takes its colour space where the surface offers it, else SDR")
{
    namespace gpu = rendering_engine::gpu;
    const VkSurfaceFormatKHR hdr10_abgr{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    const VkSurfaceFormatKHR hdr10_argb{VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
    const VkSurfaceFormatKHR scrgb{VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT};
    // A float format outside the extended linear colour space is not scRGB.
    const VkSurfaceFormatKHR float_nonlinear = nonlinear(VK_FORMAT_R16G16B16A16_SFLOAT);

    SUBCASE("a surface with every encoding")
    {
        const std::vector<VkSurfaceFormatKHR> offered{
            nonlinear(VK_FORMAT_B8G8R8A8_UNORM), hdr10_argb, hdr10_abgr, scrgb};
        const gpu::display_capabilities capabilities = vulkan::surface_display_capabilities(offered);
        CHECK(capabilities.hdr10);
        CHECK(capabilities.scrgb);

        const VkSurfaceFormatKHR hdr10 = vulkan::select_surface_format(offered, gpu::display_encoding::hdr10);
        CHECK(hdr10.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
        CHECK(hdr10.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT);
        CHECK(vulkan::surface_format_encoding(hdr10) == gpu::display_encoding::hdr10);

        const VkSurfaceFormatKHR linear = vulkan::select_surface_format(offered, gpu::display_encoding::scrgb);
        CHECK(linear.format == VK_FORMAT_R16G16B16A16_SFLOAT);
        CHECK(linear.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
        CHECK(vulkan::surface_format_encoding(linear) == gpu::display_encoding::scrgb);

        const VkSurfaceFormatKHR sdr = vulkan::select_surface_format(offered, gpu::display_encoding::sdr);
        CHECK(sdr.format == VK_FORMAT_B8G8R8A8_UNORM);
        CHECK(vulkan::surface_format_encoding(sdr) == gpu::display_encoding::sdr);
    }

    SUBCASE("the other 10-bit layout serves HDR10 when it is the only one")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_B8G8R8A8_UNORM), hdr10_argb};
        CHECK(vulkan::select_surface_format(offered, gpu::display_encoding::hdr10).format ==
              VK_FORMAT_A2R10G10B10_UNORM_PACK32);
        CHECK_FALSE(vulkan::surface_display_capabilities(offered).scrgb);
    }

    SUBCASE("an SDR surface gives the SDR format for either request")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_B8G8R8A8_UNORM), float_nonlinear};
        const gpu::display_capabilities capabilities = vulkan::surface_display_capabilities(offered);
        CHECK_FALSE(capabilities.hdr10);
        CHECK_FALSE(capabilities.scrgb);
        for (const gpu::display_encoding encoding : {gpu::display_encoding::hdr10, gpu::display_encoding::scrgb})
        {
            const VkSurfaceFormatKHR chosen = vulkan::select_surface_format(offered, encoding);
            CHECK(chosen.format == VK_FORMAT_B8G8R8A8_UNORM);
            CHECK(vulkan::surface_format_encoding(chosen) == gpu::display_encoding::sdr);
        }
    }

    SUBCASE("a 10-bit format in the SDR colour space is not HDR10")
    {
        const std::vector<VkSurfaceFormatKHR> offered{nonlinear(VK_FORMAT_A2B10G10R10_UNORM_PACK32)};
        CHECK_FALSE(vulkan::surface_display_capabilities(offered).hdr10);
        const VkSurfaceFormatKHR chosen = vulkan::select_surface_format(offered, gpu::display_encoding::hdr10);
        CHECK(vulkan::surface_format_encoding(chosen) == gpu::display_encoding::sdr);
    }
}

TEST_CASE("vulkan swapchain: only the _SRGB formats encode on store")
{
    CHECK(vulkan::is_srgb_format(VK_FORMAT_B8G8R8A8_SRGB));
    CHECK(vulkan::is_srgb_format(VK_FORMAT_R8G8B8A8_SRGB));
    CHECK(vulkan::is_srgb_format(VK_FORMAT_A8B8G8R8_SRGB_PACK32));
    CHECK_FALSE(vulkan::is_srgb_format(VK_FORMAT_B8G8R8A8_UNORM));
    CHECK_FALSE(vulkan::is_srgb_format(VK_FORMAT_A2B10G10R10_UNORM_PACK32));
}

TEST_CASE("vulkan descriptor pools: a pool that refused is retried once a set is freed to it")
{
    vulkan::descriptor_pool_occupancy occupancy;
    const uint32_t pool = occupancy.add_pool();
    CHECK(occupancy.may_allocate(pool));
    occupancy.on_allocated(pool);
    occupancy.on_allocated(pool);
    CHECK(occupancy.live_sets(pool) == 2u);

    occupancy.on_refused(pool);
    CHECK_FALSE(occupancy.may_allocate(pool));

    CHECK_FALSE(occupancy.on_freed(pool));
    CHECK(occupancy.may_allocate(pool));
    CHECK(occupancy.live_sets(pool) == 1u);

    // The last set back reports the pool empty, so it can be reset.
    CHECK(occupancy.on_freed(pool));
    CHECK(occupancy.live_sets(pool) == 0u);

    CHECK_FALSE(occupancy.may_allocate(7));
    occupancy.clear();
    CHECK(occupancy.pool_count() == 0u);
}

TEST_CASE("vulkan descriptor pools: churn reuses freed sets instead of growing the chain")
{
    simulated_chain chain;

    // A steady state of ten live sets, e.g. the bind groups a resize
    // rebuilds, then fifty rounds that free them all and allocate them
    // again: the chain never grows past what the peak needed.
    std::vector<uint32_t> live;
    live.reserve(10);
    for (int set = 0; set < 10; ++set)
    {
        live.push_back(chain.allocate());
    }
    const uint32_t steady_pools = chain.occupancy.pool_count();
    CHECK(steady_pools == 3u);

    for (int round = 0; round < 50; ++round)
    {
        // Rebuilds allocate the new set before the old one is freed (the
        // old one is still referenced by an in-flight frame).
        std::vector<uint32_t> next;
        for (const uint32_t pool : live)
        {
            next.push_back(chain.allocate());
            chain.occupancy.on_freed(pool);
        }
        live = next;
        CHECK(chain.occupancy.pool_count() == steady_pools);
    }
    const uint32_t final_pools = chain.occupancy.pool_count();
    CHECK(final_pools == steady_pools);

    uint32_t total = 0;
    for (uint32_t index = 0; index < final_pools; ++index)
    {
        total += chain.occupancy.live_sets(index);
    }
    CHECK(total == 10u);
}

TEST_CASE("vulkan bindless: the tier needs every descriptor-indexing feature it uses")
{
    VkPhysicalDeviceVulkan12Features features{};
    CHECK_FALSE(vulkan::bindless_features_supported(features));
    vulkan::enable_bindless_features(features);
    CHECK(vulkan::bindless_features_supported(features));
    features.descriptorBindingUpdateUnusedWhilePending = VK_FALSE;
    CHECK_FALSE(vulkan::bindless_features_supported(features));
}

TEST_CASE("vulkan bindless: the tables are sized to the device's update-after-bind limits")
{
    VkPhysicalDeviceVulkan12Properties properties{};
    properties.maxDescriptorSetUpdateAfterBindSampledImages = 1u << 20;
    properties.maxPerStageDescriptorUpdateAfterBindSampledImages = 1u << 20;
    properties.maxDescriptorSetUpdateAfterBindSamplers = 1u << 20;
    properties.maxPerStageDescriptorUpdateAfterBindSamplers = 1u << 20;
    properties.maxPerStageUpdateAfterBindResources = 1u << 20;

    SUBCASE("a generous device gets the preferred sizes")
    {
        const vulkan::bindless_table_sizes sizes = vulkan::bindless_table_sizes_for(properties);
        CHECK(sizes.textures == 16384);
        CHECK(sizes.samplers == 1024);
    }
    SUBCASE("each table is clamped to its own limit")
    {
        properties.maxPerStageDescriptorUpdateAfterBindSampledImages = 4096;
        properties.maxDescriptorSetUpdateAfterBindSamplers = 64;
        const vulkan::bindless_table_sizes sizes = vulkan::bindless_table_sizes_for(properties);
        CHECK(sizes.textures == 4096);
        CHECK(sizes.samplers == 64);
    }
    SUBCASE("the texture table gives way to the per-stage resource limit")
    {
        properties.maxPerStageUpdateAfterBindResources = 8192;
        const vulkan::bindless_table_sizes sizes = vulkan::bindless_table_sizes_for(properties);
        CHECK(sizes.samplers == 1024);
        CHECK(sizes.textures == 8192 - 1024);
    }
    SUBCASE("a device that cannot hold a useful table gets none")
    {
        properties.maxDescriptorSetUpdateAfterBindSampledImages = 100;
        const vulkan::bindless_table_sizes sizes = vulkan::bindless_table_sizes_for(properties);
        CHECK(sizes.textures == 0);
        CHECK(sizes.samplers == 0);
    }
}

namespace
{
    VkQueueFamilyProperties queue_family(VkQueueFlags flags, uint32_t count)
    {
        VkQueueFamilyProperties family{};
        family.queueFlags = flags;
        family.queueCount = count;
        return family;
    }
} // namespace

TEST_CASE("vulkan queues: async compute prefers the most dedicated compute family")
{
    using rendering_engine::gpu::backend::vulkan::async_compute_queue;
    using rendering_engine::gpu::backend::vulkan::queue_slot;
    const std::vector<VkQueueFamilyProperties> families{
        queue_family(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 16),
        queue_family(VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT | VK_QUEUE_SPARSE_BINDING_BIT, 2),
        queue_family(VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 8),
        queue_family(VK_QUEUE_TRANSFER_BIT, 2),
    };
    CHECK(async_compute_queue(families, 0) == queue_slot{2, 0});
}

TEST_CASE("vulkan queues: without a compute family async compute takes a second graphics queue, or none")
{
    using rendering_engine::gpu::backend::vulkan::async_compute_queue;
    using rendering_engine::gpu::backend::vulkan::queue_slot;
    const std::vector<VkQueueFamilyProperties> two{queue_family(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 2)};
    CHECK(async_compute_queue(two, 0) == queue_slot{0, 1});
    // One family with one queue, as Mesa's lavapipe has.
    const std::vector<VkQueueFamilyProperties> one{
        queue_family(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 1)};
    CHECK_FALSE(async_compute_queue(one, 0).has_value());
}

TEST_CASE("vulkan draw-count indirect: lavapipe goes without it")
{
    CHECK_FALSE(vulkan::draw_indirect_count_usable(VK_DRIVER_ID_MESA_LLVMPIPE));
    CHECK(vulkan::draw_indirect_count_usable(VK_DRIVER_ID_NVIDIA_PROPRIETARY));
    CHECK(vulkan::draw_indirect_count_usable(VK_DRIVER_ID_MESA_RADV));
    CHECK(vulkan::draw_indirect_count_usable(VK_DRIVER_ID_MOLTENVK));
}
