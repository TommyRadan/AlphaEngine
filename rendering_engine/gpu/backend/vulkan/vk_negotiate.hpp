// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_negotiate.hpp
 * @brief Device-free decisions the Vulkan backend makes: the
 *        depth-format fallback chains, the swapchain's surface format,
 *        the descriptor-pool budget of each pool in the grow-on-demand
 *        chain and the pool an allocation tries first, and whether and
 *        at what size the device carries the bindless tier.
 *
 * Everything here is a pure function over Vulkan's header constants
 * — no @c VkDevice, no loader call — so the backend can resolve its
 * tables once at init (@c vk_physical_device the depth formats,
 * @c vk_swapchain the surface format, @c vk_descriptor_allocator the
 * pool budgets and its pool bookkeeping). The caller supplies what the
 * device answers: the format-support query, backed by
 * @c vkGetPhysicalDeviceFormatProperties, and the surface formats from
 * @c vkGetPhysicalDeviceSurfaceFormatsKHR.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // The VkFormats that may back an engine depth format, most
    // preferred first. Vulkan only mandates D32_SFLOAT (and D16) as a
    // depth attachment, one of X8_D24 / D32_SFLOAT, and one of D24S8 /
    // D32S8, so the packed 24-bit formats the engine defaults to need
    // a fallback on hardware that omits them (MoltenVK, much mobile).
    // Empty for a colour format.
    std::span<const VkFormat> depth_format_candidates(texture_format format);

    // True when @p format may back a depth/stencil attachment with
    // optimal tiling. What the device answers from
    // vkGetPhysicalDeviceFormatProperties.
    using depth_attachment_query = std::function<bool(VkFormat)>;

    // The first candidate of @ref depth_format_candidates that
    // @p supports_depth_attachment accepts, or VK_FORMAT_UNDEFINED
    // when none does (or @p format is not a depth format).
    VkFormat select_depth_format(texture_format format, const depth_attachment_query& supports_depth_attachment);

    // The image aspect a resolved VkFormat carries: depth only, depth
    // + stencil, or colour. Used for the image view and the layout
    // barriers of a texture whose VkFormat was picked by the fallback
    // chain rather than derived from its texture_format.
    VkImageAspectFlags aspect_for_vk_format(VkFormat format);

    // True for a format whose stores the hardware sRGB-encodes (the
    // @c _SRGB formats a surface can offer), so a shader writing it
    // must output linear values.
    bool is_srgb_format(VkFormat format);

    // The surface format the swapchain is built with, out of the
    // @p offered list vkGetPhysicalDeviceSurfaceFormatsKHR returns, for
    // a frame encoded as @p encoding.
    //
    // HDR10 takes a 10-bit UNORM format (A2B10G10R10, else A2R10G10B10)
    // in the HDR10 ST 2084 colour space, and scRGB R16G16B16A16_SFLOAT
    // in the extended linear sRGB colour space; a surface that offers
    // neither (no VK_EXT_swapchain_colorspace, or a display without HDR)
    // gets the SDR choice below, which @ref surface_format_encoding then
    // reports.
    //
    // SDR: the engine's final passes write display-referred
    // (gamma-encoded) colour, so a UNORM format in the sRGB-nonlinear
    // colour space is preferred: B8G8R8A8 or R8G8B8A8 first, then
    // another 8- or 10-bit UNORM layout. Only when the surface offers no
    // UNORM format in that colour space is an sRGB-encoding one chosen
    // (then the tonemap pass leaves the encode to the store; see
    // @c device::swapchain_encodes_srgb), and failing that the first
    // offered. An empty list, or the single VK_FORMAT_UNDEFINED entry
    // that leaves the choice to the application, gives
    // B8G8R8A8_UNORM.
    VkSurfaceFormatKHR select_surface_format(std::span<const VkSurfaceFormatKHR> offered,
                                             display_encoding encoding = display_encoding::sdr);

    // The encoding a swapchain built with @p format presents in: HDR10
    // for the HDR10 ST 2084 colour space, scRGB for extended linear
    // sRGB, SDR for anything else.
    display_encoding surface_format_encoding(const VkSurfaceFormatKHR& format);

    // The encodings @p offered can present in: what
    // @ref select_surface_format would find for each.
    display_capabilities surface_display_capabilities(std::span<const VkSurfaceFormatKHR> offered);

    // Per-descriptor-type capacity of one pool in the chain.
    struct descriptor_pool_budget
    {
        uint32_t max_sets{0};
        uint32_t uniform_buffers{0};
        // VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, a pool size of its
        // own.
        uint32_t dynamic_uniform_buffers{0};
        // VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE and VK_DESCRIPTOR_TYPE_SAMPLER:
        // textures and their samplers are separate descriptors.
        uint32_t sampled_images{0};
        uint32_t samplers{0};
        uint32_t storage_buffers{0};
        uint32_t storage_images{0};
        // VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, in a pool only
        // where ray queries are enabled.
        uint32_t acceleration_structures{0};
    };

    // Budget of the @p pool_index-th pool (0-based). The first pool
    // holds a base budget sized for the engine's material sets (one
    // UBO + up to eight textures each) and the per-draw sets (one
    // dynamic UBO per shared ring group, a plain UBO + joint palette
    // per skinned draw); every later pool doubles the previous one until
    // the growth cap, so a scene that outgrows the first pool settles
    // into a few large pools instead of a long chain of small ones.
    descriptor_pool_budget descriptor_pool_budget_for(uint32_t pool_index);

    // Whether vkCmdDrawIndexedIndirectCount can be used on a device whose
    // driver is @p driver, given that it reports @c drawIndirectCount.
    // Not on lavapipe (Mesa's llvmpipe Vulkan driver): it keeps the count
    // buffer of a draw-count indirect draw for the plain indirect draws
    // that follow it in the render pass, so after a culled batch whose
    // count is 0 an instanced draw issues nothing. The culled draws then
    // go out as zero-instance records, as on a device without the feature.
    bool draw_indirect_count_usable(VkDriverId driver);

    // Whether @p supported (the device's Vulkan 1.2 features) has every
    // descriptor-indexing feature the bindless tier (gpu/bindless.hpp)
    // needs: runtime-sized, partially bound arrays of sampled images and
    // samplers, written after bind and while pending, indexed
    // non-uniformly.
    bool bindless_features_supported(const VkPhysicalDeviceVulkan12Features& supported);

    // Turn on, in @p enabled, the features @ref bindless_features_supported checks.
    void enable_bindless_features(VkPhysicalDeviceVulkan12Features& enabled);

    // The slot counts of the bindless tables.
    struct bindless_table_sizes
    {
        uint32_t textures{0};
        uint32_t samplers{0};
    };

    // The engine's preferred table sizes (16384 textures, 1024 samplers)
    // clamped to what @p properties allows an update-after-bind set and
    // a single stage to hold, both tables counted against the per-stage
    // resource limit; zero when the device cannot hold a useful table.
    bindless_table_sizes bindless_table_sizes_for(const VkPhysicalDeviceVulkan12Properties& properties);

    // The bookkeeping of the descriptor-pool chain, by pool index: how
    // many sets each pool holds and whether it has refused an
    // allocation since a set was last freed to it. It decides which
    // pools an allocation tries, so sets freed into an older pool are
    // reused before the chain grows: under churn (resizes rebuilding
    // their bind groups, streaming) the chain settles at the size of
    // the peak live-set count instead of growing without bound.
    class descriptor_pool_occupancy
    {
    public:
        // Record a pool appended to the chain; returns its index.
        uint32_t add_pool();

        uint32_t pool_count() const noexcept
        {
            return static_cast<uint32_t>(m_pools.size());
        }

        // Whether pool @p index is worth trying: it has not refused an
        // allocation since a set was last freed to it. A pool that
        // refused is full (or too fragmented) until something is freed.
        bool may_allocate(uint32_t index) const;

        // A set was allocated from pool @p index.
        void on_allocated(uint32_t index);

        // Pool @p index refused an allocation (out of pool memory or
        // fragmented).
        void on_refused(uint32_t index);

        // A set was freed to pool @p index. Returns true when the pool
        // now holds no set, so it may be reset to undo fragmentation.
        bool on_freed(uint32_t index);

        // The sets pool @p index holds.
        uint32_t live_sets(uint32_t index) const;

        // Forget every pool (the chain was destroyed).
        void clear() noexcept
        {
            m_pools.clear();
        }

    private:
        struct pool_state
        {
            uint32_t live_sets{0};
            bool refused{false};
        };
        std::vector<pool_state> m_pools;
    };

    /// A queue of a queue family: the family index and the queue's index in it.
    struct queue_slot
    {
        uint32_t family{0};
        uint32_t index{0};

        bool operator==(const queue_slot&) const = default;
    };

    /**
     * @brief The queue async compute runs on, given the device's queue
     *        families and the family the graphics queue (index 0) comes
     *        from: a compute family without graphics (the dedicated
     *        compute queue of most desktop GPUs), the first with the
     *        fewest other capabilities; else a second queue of the
     *        graphics family; else none, and async work runs on the
     *        graphics queue.
     */
    std::optional<queue_slot> async_compute_queue(std::span<const VkQueueFamilyProperties> families,
                                                  uint32_t graphics_family);
} // namespace rendering_engine::gpu::backend::vulkan
