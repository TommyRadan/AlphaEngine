// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_resources.hpp
 * @brief The records behind the Direct3D 12 device's resource handles.
 *
 * Internal to the backend. Every handle the device hands out names one of
 * these in a @ref handle_pool. The views a record needs (a texture's
 * shader-resource view, its render-target and depth-stencil views per
 * level and layer, its unordered-access views per level) are CPU
 * descriptors, created as the record is and copied into the
 * shader-visible heap when a bind group or a render pass names them.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_layout_tables.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#include <rendering_engine/gpu/shader_dxil_rewrite.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace D3D12MA
{
    class Allocation;
} // namespace D3D12MA

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief The most frames in flight the device keeps, and so the most copies of a dynamic buffer. */
    constexpr uint32_t max_frames_in_flight = 2;

    /** @brief The register space of the push-constant block (@c b0), where the DXIL compile puts it. */
    constexpr uint32_t push_constant_space = dxil_push_constant_space;

    struct d3d12_buffer
    {
        ID3D12Resource* resource{nullptr};
        D3D12MA::Allocation* allocation{nullptr};
        D3D12_GPU_VIRTUAL_ADDRESS address{0};
        size_t size{0};
        buffer_usage usage{0};
        buffer_usage_hint hint{buffer_usage_hint::static_data};
        uint64_t memory_bytes{0};

        // Host-visible buffers (dynamic and stream data) stay mapped.
        std::byte* mapped{nullptr};

        // A dynamic_data buffer with several frames in flight holds one
        // copy per frame slot, back to back: the host writes the current
        // slot's copy while the frames in flight read theirs, and each
        // copy catches up with the latest writes as its slot comes round.
        struct region_gap
        {
            size_t begin{0};
            size_t end{0};

            bool empty() const noexcept
            {
                return end <= begin;
            }
        };
        uint32_t region_count{1};
        size_t region_stride{0};
        uint32_t latest_region{0};
        std::array<region_gap, max_frames_in_flight> gaps{};
        // The fence value the next signal carried when the buffer was made:
        // a slot whose frame signalled below it never read the buffer, so
        // a write lands in its copy without waiting (frame_regions.hpp).
        uint64_t created_fence{0};

        /** @brief Where the copy of @p slot starts. */
        size_t region_offset(uint32_t slot) const noexcept
        {
            return region_count > 1 ? (slot % region_count) * region_stride : 0;
        }
    };

    struct d3d12_texture
    {
        ID3D12Resource* resource{nullptr};
        D3D12MA::Allocation* allocation{nullptr};
        texture_format format{texture_format::rgba8_unorm};
        DXGI_FORMAT dxgi{DXGI_FORMAT_UNKNOWN};
        texture_dimension dimension{texture_dimension::d2};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t depth{1};
        uint32_t mip_levels{1};
        uint32_t array_layers{1};
        uint32_t samples{1};
        uint32_t planes{1};
        texture_usage usage{0};
        bool is_depth{false};
        bool storage{false};
        uint64_t memory_bytes{0};
        bool counted_as_target{false};

        resource_state resting{resource_state::shader_read};

        // The whole texture as a shader reads it, and the sampler it
        // carries (a shared object from the device's sampler cache).
        D3D12_CPU_DESCRIPTOR_HANDLE srv{0};
        D3D12_CPU_DESCRIPTOR_HANDLE default_sampler{0};

        // Created on first use: render-target / depth-stencil views per
        // (level, layer), unordered-access views per level.
        std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> attachment_views;
        std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> storage_views;

        /** @brief Allocated by a render target, which destroys it with itself. */
        bool owned_by_render_target{false};

        texture_track_desc track_desc() const noexcept
        {
            return {mip_levels, array_layers, resting, resting};
        }
    };

    /** @brief A sampler of the sampler cache, as a CPU descriptor. */
    struct d3d12_sampler
    {
        D3D12_CPU_DESCRIPTOR_HANDLE native{0};
    };

    struct d3d12_shader_module
    {
        shader_stage stage{shader_stage::vertex};
        std::vector<uint8_t> dxil;
        std::vector<dxil_binding> bindings;
        // The stage reads the instance index (SV_InstanceID, which the
        // compile turns into an instance-rate attribute).
        bool instance_index{false};
        // A vertex stage's input signature: the location of every attribute
        // it declares (gpu::dxil_input_locations), which a pipeline's input
        // layout names; none when the container holds no input signature,
        // and the input layout then names every attribute of the layouts.
        std::optional<std::vector<uint32_t>> input_locations;
    };

    struct d3d12_bind_group_layout
    {
        bind_group_layout_descriptor descriptor{};
        std::vector<d3d12_layout_slot> slots;
        uint32_t table_size{0};
        uint32_t sampler_table_size{0};
        uint32_t dynamic_count{0};

        const d3d12_layout_slot* find(uint32_t binding) const noexcept
        {
            for (const d3d12_layout_slot& slot : slots)
            {
                if (slot.entry.binding == binding)
                {
                    return &slot;
                }
            }
            return nullptr;
        }
    };

    struct d3d12_bind_group
    {
        bind_group_layout layout{};
        std::vector<binding_value> entries;
        // One CBV/SRV/UAV table per frame slot when the group binds a
        // multi-buffered buffer, one otherwise.
        std::array<d3d12_descriptor_range, max_frames_in_flight> tables{};
        uint32_t table_count{0};
        // The sampler table, shared with every group that names the same
        // samplers in the same slots.
        d3d12_descriptor_range sampler_table{};
        uint64_t sampler_key{0};
        uint32_t dynamic_count{0};

        d3d12_descriptor_range table(uint32_t slot) const noexcept
        {
            if (table_count == 0)
            {
                return {};
            }
            return tables[table_count == 1 ? 0 : slot % table_count];
        }
    };

    /** @brief A root parameter of a group: its table, sampler table and root CBVs. */
    struct d3d12_group_parameters
    {
        int32_t table{-1};
        int32_t sampler_table{-1};
        // Root parameter of each dynamic uniform buffer, in the order the
        // layout lists them, which is the order set_bind_group's offsets
        // come in.
        std::vector<int32_t> root_cbvs;
        std::vector<uint32_t> root_cbv_bindings;
        // Root parameter of each storage buffer, as a shader-resource view
        // or an unordered-access view, whichever the pipeline's shaders
        // declare its register as (both when one stage reads it and
        // another writes it). A root view takes the buffer's address, so
        // any 4-byte-aligned offset binds, whatever the element size.
        struct root_buffer
        {
            int32_t parameter{-1};
            uint32_t binding{0};
            bool uav{false};
        };
        std::vector<root_buffer> root_buffers;
    };

    struct d3d12_root_signature
    {
        com_ptr<ID3D12RootSignature> object;
        // A digest of the serialised signature, for the pipeline cache.
        uint64_t digest{0};
        int32_t push_constants{-1};
        uint32_t push_constant_words{0};
        std::array<d3d12_group_parameters, max_bind_groups> groups{};
    };

    /** @brief One compiled graphics variant: the attachment formats it was built for and its state object. */
    struct d3d12_graphics_variant
    {
        attachment_formats formats{};
        // The swapchain's buffer format the variant was built for, when
        // @c formats targets the swapchain; unknown otherwise.
        DXGI_FORMAT swapchain_format{DXGI_FORMAT_UNKNOWN};
        com_ptr<ID3D12PipelineState> state;
    };

    struct d3d12_pipeline
    {
        bool compute{false};
        std::shared_ptr<d3d12_root_signature> root;
        pipeline_descriptor graphics{};
        compute_pipeline_descriptor compute_descriptor{};
        std::vector<d3d12_graphics_variant> variants;
        com_ptr<ID3D12PipelineState> compute_state;
        D3D12_PRIMITIVE_TOPOLOGY topology{D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST};
        std::array<uint32_t, 16> vertex_strides{};
        bool instance_index{false};
        // A mesh pipeline: its variants are created from a pipeline state
        // stream of its task, mesh and pixel stages, and it is drawn with
        // DispatchMesh.
        bool mesh{false};
        // Per group, whether each storage buffer binding is written (an
        // unordered-access view) rather than only read.
        std::array<std::unordered_map<uint32_t, bool>, max_bind_groups> buffer_written{};
        bool failed{false};
    };

    /**
     * @brief A set of timestamp queries: a query heap, and a read-back
     *        buffer each timestamp is resolved into as it is written, with
     *        the fence value after which its value is there.
     */
    struct d3d12_query_set
    {
        uint32_t count{0};
        ID3D12QueryHeap* heap{nullptr};
        buffer readback{};
        std::vector<uint64_t> written;
    };

    // A buffer an acceleration structure owns outright (its storage, its
    // scratch, a top-level structure's instances, the compacted size's
    // post-build target and read-back), outside the buffer table.
    struct d3d12_owned_buffer
    {
        ID3D12Resource* resource{nullptr};
        D3D12MA::Allocation* allocation{nullptr};
        D3D12_GPU_VIRTUAL_ADDRESS address{0};
        uint64_t size{0};
        // Mapped for the instances and the read-back; null otherwise.
        std::byte* mapped{nullptr};
    };

    struct d3d12_acceleration_structure
    {
        // The descriptor it was created from: a bottom-level build reads
        // its geometry, a top-level one its capacity, both its flags.
        acceleration_structure_descriptor descriptor;
        // In D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE for
        // its whole life; its address is the structure.
        d3d12_owned_buffer storage;
        // Sized for the larger of a build and an update; in COMMON, which
        // a build promotes to unordered access.
        d3d12_owned_buffer scratch;
        // A top-level structure's instances, one region of max_instances
        // records per frame slot, in GENERIC_READ for its whole life.
        d3d12_owned_buffer instances;
        uint64_t instance_region_stride{0};
        uint32_t built_instances{0};
        bool built{false};
        // With acceleration_structure_allow_compaction: the eight bytes
        // the build's post-build information is written to, the
        // read-back copy of them, the fence value the copy completes
        // with, and the size once read.
        d3d12_owned_buffer postbuild;
        d3d12_owned_buffer postbuild_readback;
        uint64_t postbuild_fence{0};
        uint64_t compacted_size{0};
    };

    struct d3d12_memory_heap
    {
        uint64_t size{0};
    };

    struct d3d12_attachment
    {
        texture tex{};
        uint32_t mip_level{0};
        uint32_t layer{0};
        bool owned{false};
    };

    struct d3d12_render_target
    {
        bool is_swapchain{false};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t sample_count{1};
        std::vector<d3d12_attachment> color;
        d3d12_attachment depth{};
        bool has_depth{false};
    };
} // namespace rendering_engine::gpu::backend::d3d12
