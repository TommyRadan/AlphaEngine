// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_pipeline_variants.hpp
 * @brief The variants of a graphics pipeline: the attachment formats a
 *        VkPipeline is compiled against under dynamic rendering, and the
 *        lock-free table of the VkPipelines one pipeline has compiled.
 *
 * Needs the Vulkan headers alone (no device, no allocator), so the unit
 * tests check the table's rules directly.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/render_target.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // The attachment formats of a dynamic-rendering instance: what a
    // graphics pipeline is compiled against
    // (VkPipelineRenderingCreateInfo) and what a secondary command buffer
    // inherits (VkCommandBufferInheritanceRenderingInfo). Two passes
    // whose attachments agree on these share every pipeline variant,
    // whatever their extent, load / store ops, mip, layer or image, so
    // every cascade, cube face and mip of a chain draws with one
    // VkPipeline and a resize keeps them all. Entries of @c color past
    // @c color_count are VK_FORMAT_UNDEFINED; @c stencil is the depth
    // format when it carries a stencil plane, otherwise undefined.
    struct vk_rendering_formats
    {
        std::array<VkFormat, max_color_attachments> color{};
        uint32_t color_count{0};
        VkFormat depth{VK_FORMAT_UNDEFINED};
        VkFormat stencil{VK_FORMAT_UNDEFINED};
        VkSampleCountFlagBits samples{VK_SAMPLE_COUNT_1_BIT};

        bool operator==(const vk_rendering_formats&) const = default;
    };

    // One VkPipeline of a graphics pipeline: the variant compiled for one
    // set of attachment formats. Whoever compiles it — a compile job on
    // the job pool, or a pass that binds it before that job ran — holds
    // @c build_mutex while it does, and publishes the result by setting
    // @c ready (release) after @c object, so a bind that finds it ready
    // reads it without a lock.
    struct vk_graphics_variant
    {
        vk_rendering_formats formats{};
        std::mutex build_mutex;
        std::atomic<VkPipeline> object{VK_NULL_HANDLE};
        std::atomic<bool> ready{false};
    };

    // The variants of one graphics pipeline, shared by its record and its
    // in-flight compile jobs. Append-only and fixed in capacity, so a
    // lookup scans the first @c count slots without a lock while the
    // secondaries of a parallel pass bind from several threads; only an
    // append takes @c append_mutex. A slot is never reused: the table
    // goes with the pipeline.
    struct vk_graphics_variant_table
    {
        static constexpr uint32_t capacity = 32;
        std::array<std::unique_ptr<vk_graphics_variant>, capacity> slots{};
        std::atomic<uint32_t> count{0};
        std::mutex append_mutex;

        vk_graphics_variant* find(const vk_rendering_formats& formats) const noexcept
        {
            const uint32_t n = count.load(std::memory_order_acquire);
            for (uint32_t i = 0; i < n; ++i)
            {
                if (slots[i]->formats == formats)
                {
                    return slots[i].get();
                }
            }
            return nullptr;
        }

        // The variant for @p formats, appended when there is none yet
        // (@p added tells which); null when the table is full.
        vk_graphics_variant* find_or_add(const vk_rendering_formats& formats, bool& added)
        {
            added = false;
            if (vk_graphics_variant* found = find(formats))
            {
                return found;
            }
            const std::lock_guard<std::mutex> lock(append_mutex);
            const uint32_t n = count.load(std::memory_order_relaxed);
            for (uint32_t i = 0; i < n; ++i)
            {
                if (slots[i]->formats == formats)
                {
                    return slots[i].get();
                }
            }
            if (n == capacity)
            {
                return nullptr;
            }
            slots[n] = std::make_unique<vk_graphics_variant>();
            slots[n]->formats = formats;
            count.store(n + 1, std::memory_order_release);
            added = true;
            return slots[n].get();
        }
    };
} // namespace rendering_engine::gpu::backend::vulkan
