// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>

#include <algorithm>
#include <array>
#include <bit>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        // depth32_float: D32_SFLOAT is a mandatory depth attachment
        // format, so the chain is one entry deep; the stencil variant
        // is listed only so a driver that somehow refuses the plain
        // format still resolves to 32-bit float depth.
        constexpr std::array<VkFormat, 2> k_depth32_float_chain{VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT};

        // depth24: the packed 24-bit format is optional; D32_SFLOAT
        // is the mandatory stand-in (same aspect, same non-linear
        // encoding the depth consumers decode), and the two stencil
        // formats are a last resort past what the spec can reach.
        constexpr std::array<VkFormat, 4> k_depth24_chain{VK_FORMAT_X8_D24_UNORM_PACK32,
                                                          VK_FORMAT_D32_SFLOAT,
                                                          VK_FORMAT_D24_UNORM_S8_UINT,
                                                          VK_FORMAT_D32_SFLOAT_S8_UINT};

        // depth24_stencil8: the spec mandates one of the two, so this
        // chain always resolves.
        constexpr std::array<VkFormat, 2> k_depth24_stencil8_chain{VK_FORMAT_D24_UNORM_S8_UINT,
                                                                   VK_FORMAT_D32_SFLOAT_S8_UINT};

        // Growth of the descriptor-pool chain: the first pool holds
        // the base budget, each later pool doubles it, capped so a
        // runaway leak grows in bounded steps.
        constexpr uint32_t k_base_sets = 256;
        constexpr uint32_t k_base_uniform_buffers = 512;
        // Dynamic uniform buffers (bind_group_layout_entry::
        // has_dynamic_offset) let one group over one buffer serve many
        // draws, so a small budget covers them.
        constexpr uint32_t k_base_dynamic_uniform_buffers = 64;
        // Every texture slot is a sampled image plus a sampler
        // descriptor (see bind_group.hpp), so the two budgets match.
        constexpr uint32_t k_base_sampled_images = 2048;
        constexpr uint32_t k_base_samplers = 2048;
        constexpr uint32_t k_base_storage_buffers = 64;
        constexpr uint32_t k_base_storage_images = 64;
        constexpr uint32_t k_base_acceleration_structures = 16;
        constexpr uint32_t k_max_growth_shift = 4;
    } // namespace

    std::span<const VkFormat> depth_format_candidates(texture_format format)
    {
        switch (format)
        {
        case texture_format::depth32_float:
            return k_depth32_float_chain;
        case texture_format::depth24:
            return k_depth24_chain;
        case texture_format::depth24_stencil8:
            return k_depth24_stencil8_chain;
        default:
            return {};
        }
    }

    VkFormat select_depth_format(texture_format format, const depth_attachment_query& supports_depth_attachment)
    {
        if (!supports_depth_attachment)
        {
            return VK_FORMAT_UNDEFINED;
        }
        for (const VkFormat candidate : depth_format_candidates(format))
        {
            if (supports_depth_attachment(candidate))
            {
                return candidate;
            }
        }
        return VK_FORMAT_UNDEFINED;
    }

    VkImageAspectFlags aspect_for_vk_format(VkFormat format)
    {
        switch (format)
        {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
            return VK_IMAGE_ASPECT_DEPTH_BIT;
        case VK_FORMAT_S8_UINT:
            return VK_IMAGE_ASPECT_STENCIL_BIT;
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default:
            return VK_IMAGE_ASPECT_COLOR_BIT;
        }
    }

    bool is_srgb_format(VkFormat format)
    {
        switch (format)
        {
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
        case VK_FORMAT_R8G8B8_SRGB:
        case VK_FORMAT_B8G8R8_SRGB:
            return true;
        default:
            return false;
        }
    }

    namespace
    {
        // The HDR10 surface format @p offered has, or nullptr.
        const VkSurfaceFormatKHR* find_hdr10(std::span<const VkSurfaceFormatKHR> offered)
        {
            constexpr std::array<VkFormat, 2> ten_bit{VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                                      VK_FORMAT_A2R10G10B10_UNORM_PACK32};
            for (const VkFormat wanted : ten_bit)
            {
                for (const VkSurfaceFormatKHR& f : offered)
                {
                    if (f.format == wanted && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
                    {
                        return &f;
                    }
                }
            }
            return nullptr;
        }

        // The scRGB surface format @p offered has, or nullptr.
        const VkSurfaceFormatKHR* find_scrgb(std::span<const VkSurfaceFormatKHR> offered)
        {
            for (const VkSurfaceFormatKHR& f : offered)
            {
                if (f.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                    f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT)
                {
                    return &f;
                }
            }
            return nullptr;
        }
    } // namespace

    display_encoding surface_format_encoding(const VkSurfaceFormatKHR& format)
    {
        switch (format.colorSpace)
        {
        case VK_COLOR_SPACE_HDR10_ST2084_EXT:
            return display_encoding::hdr10;
        case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT:
            return display_encoding::scrgb;
        default:
            return display_encoding::sdr;
        }
    }

    display_capabilities surface_display_capabilities(std::span<const VkSurfaceFormatKHR> offered)
    {
        display_capabilities capabilities;
        capabilities.hdr10 = find_hdr10(offered) != nullptr;
        capabilities.scrgb = find_scrgb(offered) != nullptr;
        return capabilities;
    }

    VkSurfaceFormatKHR select_surface_format(std::span<const VkSurfaceFormatKHR> offered, display_encoding encoding)
    {
        if (encoding == display_encoding::hdr10)
        {
            if (const VkSurfaceFormatKHR* hdr10 = find_hdr10(offered))
            {
                return *hdr10;
            }
        }
        else if (encoding == display_encoding::scrgb)
        {
            if (const VkSurfaceFormatKHR* scrgb = find_scrgb(offered))
            {
                return *scrgb;
            }
        }
        constexpr VkSurfaceFormatKHR fallback{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        if (offered.empty() || (offered.size() == 1 && offered.front().format == VK_FORMAT_UNDEFINED))
        {
            return fallback;
        }
        // UNORM layouts in order of preference: the two 8-bit ones every
        // desktop driver offers, then the packed 8- and 10-bit ones some
        // surfaces offer instead.
        constexpr std::array<VkFormat, 5> unorm_preference{VK_FORMAT_B8G8R8A8_UNORM,
                                                           VK_FORMAT_R8G8B8A8_UNORM,
                                                           VK_FORMAT_A8B8G8R8_UNORM_PACK32,
                                                           VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                                           VK_FORMAT_A2R10G10B10_UNORM_PACK32};
        for (const VkFormat wanted : unorm_preference)
        {
            for (const VkSurfaceFormatKHR& f : offered)
            {
                if (f.format == wanted && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                {
                    return f;
                }
            }
        }
        for (const VkSurfaceFormatKHR& f : offered)
        {
            if (is_srgb_format(f.format) && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            {
                return f;
            }
        }
        return offered.front();
    }

    descriptor_pool_budget descriptor_pool_budget_for(uint32_t pool_index)
    {
        const uint32_t scale = 1u << std::min(pool_index, k_max_growth_shift);
        descriptor_pool_budget budget{};
        budget.max_sets = k_base_sets * scale;
        budget.uniform_buffers = k_base_uniform_buffers * scale;
        budget.dynamic_uniform_buffers = k_base_dynamic_uniform_buffers * scale;
        budget.sampled_images = k_base_sampled_images * scale;
        budget.samplers = k_base_samplers * scale;
        budget.storage_buffers = k_base_storage_buffers * scale;
        budget.storage_images = k_base_storage_images * scale;
        budget.acceleration_structures = k_base_acceleration_structures * scale;
        return budget;
    }

    bool draw_indirect_count_usable(VkDriverId driver)
    {
        return driver != VK_DRIVER_ID_MESA_LLVMPIPE;
    }

    bool bindless_features_supported(const VkPhysicalDeviceVulkan12Features& supported)
    {
        return supported.runtimeDescriptorArray == VK_TRUE && supported.descriptorBindingPartiallyBound == VK_TRUE &&
               supported.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
               supported.descriptorBindingUpdateUnusedWhilePending == VK_TRUE &&
               supported.shaderSampledImageArrayNonUniformIndexing == VK_TRUE;
    }

    void enable_bindless_features(VkPhysicalDeviceVulkan12Features& enabled)
    {
        enabled.runtimeDescriptorArray = VK_TRUE;
        enabled.descriptorBindingPartiallyBound = VK_TRUE;
        enabled.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        enabled.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        enabled.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    }

    bindless_table_sizes bindless_table_sizes_for(const VkPhysicalDeviceVulkan12Properties& properties)
    {
        constexpr uint32_t preferred_textures = 16384;
        constexpr uint32_t preferred_samplers = 1024;
        // Below this a table is not worth having: the engine's own
        // start-up textures would not fit.
        constexpr uint32_t minimum_textures = 256;
        constexpr uint32_t minimum_samplers = 16;

        bindless_table_sizes sizes{};
        sizes.textures = std::min({preferred_textures,
                                   properties.maxDescriptorSetUpdateAfterBindSampledImages,
                                   properties.maxPerStageDescriptorUpdateAfterBindSampledImages});
        sizes.samplers = std::min({preferred_samplers,
                                   properties.maxDescriptorSetUpdateAfterBindSamplers,
                                   properties.maxPerStageDescriptorUpdateAfterBindSamplers});
        // Both tables count against one stage's resource limit; the
        // texture table gives way first.
        const uint32_t per_stage = properties.maxPerStageUpdateAfterBindResources;
        if (sizes.textures + sizes.samplers > per_stage)
        {
            sizes.textures = per_stage > sizes.samplers ? per_stage - sizes.samplers : 0;
        }
        if (sizes.textures < minimum_textures || sizes.samplers < minimum_samplers)
        {
            return {};
        }
        return sizes;
    }

    uint32_t descriptor_pool_occupancy::add_pool()
    {
        m_pools.emplace_back();
        return static_cast<uint32_t>(m_pools.size() - 1);
    }

    bool descriptor_pool_occupancy::may_allocate(uint32_t index) const
    {
        return index < m_pools.size() && !m_pools[index].refused;
    }

    void descriptor_pool_occupancy::on_allocated(uint32_t index)
    {
        if (index < m_pools.size())
        {
            ++m_pools[index].live_sets;
        }
    }

    void descriptor_pool_occupancy::on_refused(uint32_t index)
    {
        if (index < m_pools.size())
        {
            m_pools[index].refused = true;
        }
    }

    bool descriptor_pool_occupancy::on_freed(uint32_t index)
    {
        if (index >= m_pools.size())
        {
            return false;
        }
        pool_state& pool = m_pools[index];
        if (pool.live_sets > 0)
        {
            --pool.live_sets;
        }
        pool.refused = false;
        return pool.live_sets == 0;
    }

    uint32_t descriptor_pool_occupancy::live_sets(uint32_t index) const
    {
        return index < m_pools.size() ? m_pools[index].live_sets : 0;
    }

    std::optional<queue_slot> async_compute_queue(std::span<const VkQueueFamilyProperties> families,
                                                  uint32_t graphics_family)
    {
        std::optional<queue_slot> best;
        int best_extra = 0;
        for (uint32_t i = 0; i < families.size(); ++i)
        {
            const VkQueueFlags flags = families[i].queueFlags;
            if ((flags & VK_QUEUE_COMPUTE_BIT) == 0u || (flags & VK_QUEUE_GRAPHICS_BIT) != 0u ||
                families[i].queueCount == 0)
            {
                continue;
            }
            // Fewer other capabilities: a family that also does video or
            // sparse binding is a less dedicated compute queue.
            const int extra =
                std::popcount(static_cast<uint32_t>(flags & ~(VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT)));
            if (!best.has_value() || extra < best_extra)
            {
                best = queue_slot{i, 0};
                best_extra = extra;
            }
        }
        if (best.has_value())
        {
            return best;
        }
        if (graphics_family < families.size() && families[graphics_family].queueCount > 1 &&
            (families[graphics_family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0u)
        {
            return queue_slot{graphics_family, 1};
        }
        return std::nullopt;
    }
} // namespace rendering_engine::gpu::backend::vulkan
