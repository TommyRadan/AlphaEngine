// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file bindless.hpp
 * @brief The bindless tier of the binding model: device-wide tables of
 *        every sampled texture and every sampler, indexed from shaders.
 *
 * @section bindless_tier The bindless tier
 *
 * Alongside bind groups (bind_group.hpp), a device that reports
 * @c device_features::bindless keeps two device-wide tables: every
 * texture created with @c texture_usage_sampled (single-sampled) gets a
 * slot in the texture table, and every sampler the device builds (each
 * entry of its sampler cache, so each standalone sampler and each
 * texture's own sampling state) a slot in the sampler table. A slot is a
 * @ref bindless_index, stable for the resource's lifetime:
 * @c device::bindless_index returns it. A shader reads the tables
 * through the bind group @c device::bindless_bind_group, whose layout
 * (@c device::bindless_bind_group_layout) a pipeline places at group
 * @ref bindless_group, and indexes them with values it reads from a
 * buffer or a push constant (shaders/include/bindless.hlsli): a draw then
 * names its textures by number instead of binding a group of its own,
 * which is what a GPU-driven scene that issues many draws from one
 * indirect buffer needs.
 *
 * Rules every backend keeps:
 *   - a slot is written when its resource is created and released when
 *     the resource is destroyed, and a released slot is reused only once
 *     every frame that could have read it has retired, so an index a
 *     frame in flight still reads never names another resource;
 *   - an unwritten slot may not be read (the tables are partially
 *     bound): a shader reads only indices the CPU handed it;
 *   - a texture read through the table is in its resting state
 *     (@c resource_state::shader_read for a sampled texture, see
 *     gpu/resource_state.hpp): the state tracker sees only the resources
 *     a command buffer binds or attaches, so a texture written earlier in
 *     the same command buffer is bound through a bind group instead;
 *   - the tables hold at most @c device_limits::max_bindless_textures and
 *     @c max_bindless_samplers entries; past that a resource gets
 *     @ref invalid_bindless_index (logged once) and is still usable
 *     through bind groups.
 *
 * @subsection bindless_backends Backend mapping
 *
 *   - **Vulkan** (descriptor indexing, core in 1.2): one descriptor set
 *     with a @c SAMPLED_IMAGE array at @ref bindless_texture_binding and
 *     a @c SAMPLER array at @ref bindless_sampler_binding, both
 *     @c PARTIALLY_BOUND and @c UPDATE_AFTER_BIND (from an
 *     update-after-bind pool), so a slot is written while command
 *     buffers that bind the set are pending. A shader declares the
 *     texture array once per image type it reads (@c texture2D,
 *     @c textureCube, ...) at the same binding, and indexes with
 *     @c nonuniformEXT where the index varies within a draw.
 *   - **D3D12** (Shader Model 6.6 dynamic resources): the texture table
 *     is the shader-visible CBV/SRV/UAV heap and the sampler table the
 *     sampler heap; a shader reads @c ResourceDescriptorHeap[index] and
 *     @c SamplerDescriptorHeap[index], and the root signature sets
 *     @c CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED and
 *     @c SAMPLER_HEAP_DIRECTLY_INDEXED. The bind group is then empty.
 *   - **Metal** (argument buffers tier 2): one argument buffer holding
 *     an array of textures and an array of samplers, bound at the buffer
 *     index of @ref bindless_group, with every texture it holds made
 *     resident through @c useResource / @c useHeap.
 *
 * The slot bookkeeping (@ref bindless_slot_allocator) runs without a
 * device and is unit-tested.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    /// @brief A slot in one of the bindless tables.
    using bindless_index = uint32_t;

    /// @brief No slot: the resource is not in the table (no bindless tier, a full table, not sampled).
    constexpr bindless_index invalid_bindless_index = ~bindless_index{0};

    /// @brief The bind-group index a pipeline places the bindless group at: the last of the four.
    constexpr uint32_t bindless_group = 3;

    /// @brief The binding of the texture table within the bindless group.
    constexpr uint32_t bindless_texture_binding = 0;

    /// @brief The binding of the sampler table within the bindless group.
    constexpr uint32_t bindless_sampler_binding = 1;

    /**
     * @brief Hands out the slots of one bindless table.
     *
     * Slots are handed out lowest first, so a table stays compact. A
     * released slot is free at once: the backend calls @ref release only
     * once the frames that could read the slot have retired (through its
     * deferred-destroy queue), which keeps the bookkeeping here free of
     * any notion of frames.
     */
    class ALPHA_API bindless_slot_allocator
    {
    public:
        bindless_slot_allocator() = default;

        /// @brief A table of @p capacity slots, all free.
        explicit bindless_slot_allocator(uint32_t capacity);

        /// @brief The lowest free slot, or @ref invalid_bindless_index when every slot is taken.
        bindless_index allocate();

        /// @brief Frees @p index; a slot that is not allocated is left alone.
        void release(bindless_index index);

        /// @brief The number of slots in the table.
        uint32_t capacity() const noexcept
        {
            return m_capacity;
        }

        /// @brief The slots allocated and not yet released.
        uint32_t live() const noexcept
        {
            return m_live;
        }

        /// @brief The largest @ref live has been: slots go out lowest first, so a new slot is taken only when
        ///        every lower one is live.
        uint32_t high_water() const noexcept
        {
            return m_next;
        }

    private:
        uint32_t m_capacity{0};
        // The next never-used slot; every slot below it has been handed
        // out at least once.
        bindless_index m_next{0};
        // Released slots ready for reuse, a min-heap so the lowest is
        // handed out first.
        std::vector<bindless_index> m_free;
        // Whether each slot below m_next is allocated.
        std::vector<bool> m_allocated;
        uint32_t m_live{0};
    };
} // namespace rendering_engine::gpu
