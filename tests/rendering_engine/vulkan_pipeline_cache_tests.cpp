// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <rendering_engine/gpu/backend/vulkan/vk_pipeline_cache.hpp>

namespace
{
    namespace vulkan = rendering_engine::gpu::backend::vulkan;

    VkPhysicalDeviceProperties gpu_properties(uint32_t device, uint8_t uuid)
    {
        VkPhysicalDeviceProperties properties{};
        properties.vendorID = 0x10de;
        properties.deviceID = device;
        properties.driverVersion = 7;
        std::memset(properties.pipelineCacheUUID, uuid, VK_UUID_SIZE);
        return properties;
    }

    // A cache's data as the driver of @p properties writes it: its header version one, then a payload.
    std::vector<std::byte> cache_of(const VkPhysicalDeviceProperties& properties)
    {
        VkPipelineCacheHeaderVersionOne header{};
        header.headerSize = sizeof(header);
        header.headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
        header.vendorID = properties.vendorID;
        header.deviceID = properties.deviceID;
        std::memcpy(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE);
        std::vector<std::byte> data(sizeof(header) + 64, std::byte{0x5a});
        std::memcpy(data.data(), &header, sizeof(header));
        return data;
    }
} // namespace

TEST_CASE("vulkan pipeline cache: a shared cache of this GPU and driver is taken, one of another is ignored")
{
    const VkPhysicalDeviceProperties here = gpu_properties(0x2684, 0x11);
    const std::vector<std::byte> same = cache_of(here);
    const std::vector<uint8_t> seed = vulkan::shared_pipeline_cache_seed(same, here);
    REQUIRE(seed.size() == same.size());
    CHECK(std::memcmp(seed.data(), same.data(), seed.size()) == 0);

    // Another GPU, or another driver of the same GPU, wrote it.
    CHECK(vulkan::shared_pipeline_cache_seed(cache_of(gpu_properties(0x2704, 0x11)), here).empty());
    CHECK(vulkan::shared_pipeline_cache_seed(cache_of(gpu_properties(0x2684, 0x22)), here).empty());
    // Too short to hold a header.
    const std::vector<std::byte> cut(same.begin(), same.begin() + 8);
    CHECK(vulkan::shared_pipeline_cache_seed(cut, here).empty());
    CHECK(vulkan::shared_pipeline_cache_seed({}, here).empty());
}

TEST_CASE("vulkan pipeline cache: the identity a cache is shared under names the GPU and its driver")
{
    const VkPhysicalDeviceProperties here = gpu_properties(0x2684, 0x11);
    CHECK(vulkan::pipeline_cache_identity(here) == vulkan::pipeline_cache_identity(gpu_properties(0x2684, 0x11)));
    CHECK(vulkan::pipeline_cache_identity(here) != vulkan::pipeline_cache_identity(gpu_properties(0x2704, 0x11)));
    CHECK(vulkan::pipeline_cache_identity(here) != vulkan::pipeline_cache_identity(gpu_properties(0x2684, 0x22)));
    VkPhysicalDeviceProperties newer = here;
    newer.driverVersion = 8;
    CHECK(vulkan::pipeline_cache_identity(here) != vulkan::pipeline_cache_identity(newer));
}
