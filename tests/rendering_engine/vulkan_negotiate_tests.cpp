// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>

namespace
{
    namespace vulkan = rendering_engine::gpu::backend::vulkan;

    VkSurfaceFormatKHR nonlinear(VkFormat format)
    {
        return VkSurfaceFormatKHR{format, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    }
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

TEST_CASE("vulkan swapchain: only the _SRGB formats encode on store")
{
    CHECK(vulkan::is_srgb_format(VK_FORMAT_B8G8R8A8_SRGB));
    CHECK(vulkan::is_srgb_format(VK_FORMAT_R8G8B8A8_SRGB));
    CHECK(vulkan::is_srgb_format(VK_FORMAT_A8B8G8R8_SRGB_PACK32));
    CHECK_FALSE(vulkan::is_srgb_format(VK_FORMAT_B8G8R8A8_UNORM));
    CHECK_FALSE(vulkan::is_srgb_format(VK_FORMAT_A2B10G10R10_UNORM_PACK32));
}
