// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device.hpp
 * @brief @c d3d12_device: the Direct3D 12 implementation of
 *        @ref rendering_engine::gpu::device.
 *
 * Internal to the backend; @c create_device builds it for
 * @c backend_type::d3d12. It is a facade over one component per
 * responsibility, as the Vulkan device is: the DXGI factory and adapter,
 * the @c ID3D12Device and its direct queue, the debug layer's message
 * pump (@c d3d12_debug.hpp), the frames in flight (@c d3d12_frame.hpp),
 * the CPU descriptor heaps (@c d3d12_descriptor_heap.hpp) and the
 * swapchain (@c d3d12_swapchain.hpp), with the resource tables
 * (@c d3d12_resources.hpp) as its members.
 *
 * Bring-up picks the adapter (the highest-performance hardware adapter
 * with feature level 11.0, or WARP when @c device_options::software_adapter
 * asks for it), turns the debug layer on first when
 * @c device_options::debug_layer asks for it, and creates the swapchain
 * for the window's @c HWND (@c surface_desc::native_handle).
 *
 * What is recorded so far: every render pass over the swapchain opens
 * with its clears on the window's buffers, and a frame that touched them
 * presents. Resources are created as records behind valid handles, a
 * buffer with a CPU copy of its contents; pipelines, bind groups and
 * draws, compute and copies are accepted and record nothing, which the
 * device says once, at bring-up.
 *
 * Device removal is handled as the Vulkan backend handles device loss:
 * the first call that reports it logs a fatal line with the removal
 * reason, nothing is submitted afterwards, and the next @c end_frame
 * throws, once.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_debug.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_pipeline_cache.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_resources.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_transfer.hpp>
#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/frame_pacing.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/upload_ring.hpp>

namespace D3D12MA
{
    class Allocator;
    class Pool;
} // namespace D3D12MA

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_device final : public device
    {
    public:
        explicit d3d12_device(const device_options& options);
        ~d3d12_device() override;

        void init(const surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;

        texture_usage format_support(texture_format format) const override;
        shader_target shader_code_target() const noexcept override;

        buffer create_buffer(const buffer_descriptor& descriptor) override;
        texture create_texture(const texture_descriptor& descriptor) override;
        texture_memory_requirements texture_memory(const texture_descriptor& descriptor) override;
        memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) override;
        memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
        float texture_anisotropy() const noexcept override
        {
            return m_texture_anisotropy;
        }
        sampler create_sampler(const sampler_descriptor& descriptor) override;
        shader_module create_shader_module(const shader_module_descriptor& descriptor) override;
        bind_group_layout create_bind_group_layout(const bind_group_layout_descriptor& descriptor) override;
        pipeline create_pipeline(const pipeline_descriptor& descriptor) override;
        pipeline create_compute_pipeline(const compute_pipeline_descriptor& descriptor) override;
        void prewarm_attachment_formats(const attachment_formats& formats) override;
        void set_pipeline_compile_jobs(core::job_pool* jobs) override;
        pipeline_compile_stats compile_stats() const override;
        bind_group create_bind_group(const bind_group_descriptor& descriptor) override;
        query_set create_query_set(const query_set_descriptor& descriptor) override;

        void destroy(buffer handle) override;
        void destroy(texture handle) override;
        void destroy(sampler handle) override;
        void destroy(shader_module handle) override;
        void destroy(bind_group_layout handle) override;
        void destroy(pipeline handle) override;
        void destroy(bind_group handle) override;
        void destroy(query_set handle) override;
        void destroy(acceleration_structure handle) override;

        // Acceleration structures (d3d12_device_acceleration_structure.cpp).
        acceleration_structure
        create_acceleration_structure(const acceleration_structure_descriptor& descriptor) override;
        uint64_t acceleration_structure_compacted_size(acceleration_structure source) override;
        acceleration_structure create_compacted_acceleration_structure(acceleration_structure source) override;
        void destroy(memory_heap handle) override;

        void write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset) override;
        bool read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset) override;
        upload_allocation allocate_upload(size_t size) override;
        buffer upload_buffer() const noexcept override;

        void write_texture(texture texture_handle, const void* data, size_t size) override;
        bool write_texture_region(texture texture_handle,
                                  const texture_write_region& region,
                                  const void* data,
                                  size_t size) override;
        bool read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size) override;
        void write_texture_3d(texture texture_handle, const void* data, size_t size) override;
        void write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size) override;
        void generate_mipmaps(texture texture_handle) override;

        render_target swapchain_target() override;
        void resize_swapchain(uint32_t width, uint32_t height) override;
        bool swapchain_suspended() const override;
        bool swapchain_encodes_srgb() const override;
        display_encoding active_display_encoding() const override;
        display_capabilities query_display_capabilities() const override;
        render_target create_render_target(const render_target_descriptor& descriptor) override;
        void destroy(render_target handle) override;
        texture render_target_color_texture(render_target handle, uint32_t index = 0) override;
        texture render_target_depth_texture(render_target handle) override;

        bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) override;

        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;
        void begin_frame() override;
        void end_frame() override;
        bool present_intermediate() override;

        std::unique_ptr<command_encoder> create_command_encoder() override;
        void submit(std::unique_ptr<command_encoder> encoder) override;

        std::unique_ptr<overlay_renderer> create_overlay_renderer() override;

        void set_debug_name(buffer handle, const char* name) override;
        void set_debug_name(texture handle, const char* name) override;
        void set_debug_name(sampler handle, const char* name) override;
        void set_debug_name(pipeline handle, const char* name) override;
        void set_debug_name(render_target handle, const char* name) override;

        texture placeholder_texture(texture_dimension dimension) const noexcept override;

#if defined(ALPHAENGINE_TOOLS)
        bool reload_shader_modules(const std::vector<shader_module_update>& updates) override;
        bool shader_module_live(shader_module module) override;
#endif

        // -- Backend-internal -------------------------------------------

        ID3D12Device* native() const noexcept
        {
            return m_device.Get();
        }

        d3d12_frame& frame() noexcept
        {
            return m_frame;
        }

        ID3D12CommandQueue* queue() const noexcept
        {
            return m_queue.Get();
        }

        d3d12_swapchain& swapchain() noexcept
        {
            return m_swapchain;
        }

        // A command encoder began drawing into the swapchain (@p delta 1),
        // or one that did was submitted or dropped (-1): a present inside
        // the frame requires every such encoder submitted first.
        void note_swapchain_encoder(int delta) noexcept
        {
            m_swapchain_encoders += delta;
        }

        const d3d12_render_target* lookup_render_target(render_target handle) const;
        d3d12_buffer* lookup_buffer(buffer handle);
        d3d12_texture* lookup_texture(texture handle);
        d3d12_pipeline* lookup_pipeline(pipeline handle);
        d3d12_bind_group* lookup_bind_group(bind_group handle);

        d3d12_gpu_descriptor_heap& view_heap() noexcept
        {
            return m_view_heap;
        }

        d3d12_gpu_descriptor_heap& sampler_heap() noexcept
        {
            return m_sampler_heap;
        }

        /** @brief Binds the shader-visible heaps on @p list; every list that binds a group calls it once. */
        void bind_descriptor_heaps(ID3D12GraphicsCommandList* list);

        /**
         * @brief The render-target or depth-stencil view of @p tex at
         *        @p mip, @p layer, created on first use.
         */
        D3D12_CPU_DESCRIPTOR_HANDLE attachment_view(d3d12_texture& tex, uint32_t mip, uint32_t layer);

        /**
         * @brief The pipeline state of @p record for @p formats, compiled on
         *        first use (counted as a compile while recording when
         *        @p recording); null on failure.
         */
        ID3D12PipelineState* graphics_state(d3d12_pipeline& record, const attachment_formats& formats, bool recording);

        /** @brief The attachment formats a pass over @p target renders into. */
        attachment_formats formats_of(const d3d12_render_target& target, bool use_depth) const;

        /**
         * @brief Gets @p group ready to bind: the current slot's copies of
         *        its multi-buffered buffers up to date. @return The table to
         *        bind.
         */
        d3d12_descriptor_range prepare_bind_group(d3d12_bind_group& group);

        /** @brief The address a dynamic uniform buffer of @p group at @p binding reads from, before its offset. */
        D3D12_GPU_VIRTUAL_ADDRESS bind_group_buffer_address(const d3d12_bind_group& group, uint32_t binding);

        /** @brief The address the storage buffer of @p group at @p binding is bound at, in the current slot. */
        D3D12_GPU_VIRTUAL_ADDRESS bind_group_storage_address(const d3d12_bind_group& group, uint32_t binding);

        /** @brief Translates what @p states recorded since its last take into barriers on @p list. */
        void record_transitions(ID3D12GraphicsCommandList* list, resource_state_tracker& states);

        /** @brief The tracker key of the swapchain's buffer @p index, and of its depth buffer. */
        static uint64_t swapchain_buffer_key(uint32_t index) noexcept;
        static uint64_t swapchain_depth_key() noexcept;

        /** @brief Moves @p target's attachments into their states for a pass described by @p descriptor. */
        void transition_render_pass_attachments(ID3D12GraphicsCommandList* list,
                                                resource_state_tracker& states,
                                                const d3d12_render_target& target,
                                                const render_pass_descriptor& descriptor,
                                                bool use_depth,
                                                bool use_shading_rate_image);

        /** @brief The buffer the vertex stage's instance index is read from, bound beside every pipeline that needs it.
         */
        D3D12_VERTEX_BUFFER_VIEW instance_index_view() const noexcept
        {
            return m_instance_index_view;
        }

        /** @brief Executes the transfer list now, ahead of the next submission. */
        void flush_transfers()
        {
            m_transfer.flush();
        }

        /** @brief Brings the current frame slot's copy of a multi-buffered @p record up to date before it is read. */
        void ensure_buffer_current(d3d12_buffer& record)
        {
            const std::lock_guard lock{m_record_mutex};
            ensure_host_region_current(record);
        }

        /**
         * @brief A buffer of at least @p size bytes in device memory for a
         *        copy recorded now to write and read back again: the placed
         *        footprint a texture copy passes through on its way to rows a
         *        footprint cannot take (d3d12_copy_footprint.hpp). Every such
         *        copy shares it, moving it through the copy states and back to
         *        rest in its own tracker, so its barriers order it after the
         *        copies recorded before it; a larger one replaces it, the old
         *        one released once the GPU is done with it. Invalid when none
         *        could be made.
         */
        buffer copy_scratch(size_t size);

        /** @brief Records a fill of @p size bytes of @p record at @p offset with @p value, on @p list. */
        bool fill_buffer(ID3D12GraphicsCommandList* list,
                         resource_state_tracker& states,
                         uint64_t key,
                         d3d12_buffer& record,
                         size_t offset,
                         size_t size,
                         uint32_t value);

        /** @brief Writes timestamp @p index of @p set on @p list, and resolves it into the set's read-back buffer. */
        void
        write_timestamp(ID3D12GraphicsCommandList* list, resource_state_tracker& states, query_set set, uint32_t index);

        /** @brief The command signature of indexed draws whose arguments are @p stride bytes apart. */
        ID3D12CommandSignature* draw_indexed_signature(uint32_t stride);

        /** @brief The command signature of mesh-task launches whose arguments are @p stride bytes apart. */
        ID3D12CommandSignature* dispatch_mesh_signature(uint32_t stride);

        /**
         * @brief Records in @p states the state every resource @p group names
         *        enters for a dispatch of @p pipeline, which binds it at
         *        @p group_index.
         */
        void use_compute_bindings(resource_state_tracker& states,
                                  const d3d12_pipeline& pipeline,
                                  bind_group group,
                                  uint32_t group_index);

        /**
         * @brief Records on @p list a build or refit of the bottom-level
         *        structure @p target from its geometry, the geometry's
         *        buffers moved into shader-resource state through @p states
         *        first, with UAV barriers around it.
         */
        void record_bottom_level_build(ID3D12GraphicsCommandList* list,
                                       resource_state_tracker& states,
                                       acceleration_structure target,
                                       acceleration_structure_build_mode mode);
        /** @brief The same for the top-level structure @p target over @p instances. */
        void record_top_level_build(ID3D12GraphicsCommandList* list,
                                    acceleration_structure target,
                                    std::span<const acceleration_structure_instance> instances,
                                    acceleration_structure_build_mode mode);
        /** @brief Records on @p list the compacting copy of @p source into @p target. */
        void record_acceleration_structure_compaction(ID3D12GraphicsCommandList* list,
                                                      acceleration_structure target,
                                                      acceleration_structure source);
        /** @brief The GPU address of a live structure, 0 for none. */
        D3D12_GPU_VIRTUAL_ADDRESS acceleration_structure_address(acceleration_structure handle);

        /** @brief The vertex-buffer slot the instance index is bound at. */
        static constexpr uint32_t instance_index_slot = 15;

        /** @brief Whether the device was removed; nothing is submitted once it has been. */
        bool device_removed() const noexcept
        {
            return m_removed;
        }

        /**
         * @brief Records a failed @p result of @p what: a removed device is
         *        logged once, fatally, with the reason the device gives;
         *        anything else is an error. @return Whether it succeeded.
         */
        bool check(HRESULT result, const char* what);

        /** @brief Notes that a list submitted this frame wrote the swapchain's current buffer. */
        void note_swapchain_written() noexcept
        {
            m_swapchain_written = true;
        }

    private:
        // Helpers of d3d12_device_acceleration_structure.cpp.
        bool create_owned_buffer(d3d12_owned_buffer& out,
                                 uint64_t size,
                                 D3D12_HEAP_TYPE heap,
                                 D3D12_RESOURCE_STATES state,
                                 bool unordered_access,
                                 const wchar_t* name);
        bool allocate_acceleration_structure(d3d12_acceleration_structure& record,
                                             uint64_t storage_size,
                                             uint64_t scratch_size);
        void release_acceleration_structure(d3d12_acceleration_structure& record, bool now);
        void destroy_acceleration_structures();
        // After a build of @p record on @p list: its post-build compacted
        // size, written and copied to its read-back buffer.
        void record_compacted_size(ID3D12GraphicsCommandList4* list, d3d12_acceleration_structure& record);

        bool create_adapter(bool debug_layer);
        bool create_allocator();
        void create_default_textures();
        void create_instance_index_buffer();
        bool create_buffer_resource(d3d12_buffer& record, uint64_t bytes, const wchar_t* name);
        void upload_buffer_range(uint64_t key, d3d12_buffer& record, size_t offset, const void* data, size_t size);
        void sync_host_region(d3d12_buffer& record, uint32_t slot, size_t skip_begin, size_t skip_end);
        void ensure_host_region_current(d3d12_buffer& record);
        // The copies of a multi-buffered @p record a host write for the
        // current slot lands in, as gpu::regions_to_write gives them; the
        // current slot's copy is safe to write once @p wait_first is
        // false, or after a wait for the slot.
        uint32_t host_write_regions(const d3d12_buffer& record, bool& wait_first) const;
        bool describe_texture(const texture_descriptor& descriptor, d3d12_texture& record, D3D12_RESOURCE_DESC& desc);
        void upload_texture_region(uint64_t key,
                                   d3d12_texture& record,
                                   uint32_t mip,
                                   uint32_t layer,
                                   uint32_t x,
                                   uint32_t y,
                                   uint32_t z,
                                   uint32_t width,
                                   uint32_t height,
                                   uint32_t depth,
                                   const void* data,
                                   size_t size);
        D3D12_CPU_DESCRIPTOR_HANDLE cached_sampler(const sampler_descriptor& descriptor);
        void write_group_tables(d3d12_bind_group& group, const d3d12_bind_group_layout& layout);
        void release_bind_group_tables(d3d12_bind_group& group);
        texture default_texture(texture_dimension dimension) const noexcept;
        std::shared_ptr<d3d12_root_signature> create_root_signature(const std::vector<bind_group_layout>& layouts,
                                                                    const std::vector<push_constant_range>& push,
                                                                    std::span<const d3d12_shader_module* const> stages);
        com_ptr<ID3D12PipelineState> compile_graphics_state(const d3d12_pipeline& record,
                                                            const attachment_formats& formats);
        void destroy_texture_record(d3d12_texture& record);
        bool create_device();
        void query_capabilities();
        void note_device_removed(const char* what);
        // At a frame top: rebuild the swapchain when the requested display
        // encoding changed, and hand an HDR10 swapchain the current
        // metadata once per rebuild and per change.
        void apply_display_output();

        device_options m_options;
        bool m_initialised{false};

        com_ptr<IDXGIFactory4> m_factory;
        com_ptr<IDXGIAdapter1> m_adapter;
        com_ptr<ID3D12Device> m_device;
        // The DXR interface, where the device has inline ray tracing
        // (raytracing tier 1.1 and shader model 6.5); null otherwise.
        com_ptr<ID3D12Device5> m_device5;
        com_ptr<ID3D12CommandQueue> m_queue;
        std::string m_adapter_name;
        bool m_software_adapter{false};
        bool m_tearing_supported{false};

        d3d12_message_pump m_messages;
        d3d12_frame m_frame;
        d3d12_cpu_descriptor_heap m_rtv_heap;
        d3d12_cpu_descriptor_heap m_dsv_heap;
        d3d12_swapchain m_swapchain;
        render_target m_swapchain_target{};
        bool m_swapchain_written{false};
        // The display encoding the swapchain was last asked for, and the
        // swapchain generation and metadata revision last handed to the
        // display; see apply_display_output.
        display_encoding m_applied_display_encoding{display_encoding::sdr};
        uint64_t m_hdr_metadata_generation{0};
        uint32_t m_hdr_metadata_applied_revision{0};

        bool m_removed{false};
        bool m_removed_thrown{false};

        // When a frame that presented inside itself presents its final
        // buffer (present_intermediate), and whether this frame did.
        frame_pacer m_pacer;
        bool m_presented_intermediate{false};
        // The command encoders drawing into the swapchain not yet submitted.
        int m_swapchain_encoders{0};
        // Whether the device records device-removal breadcrumbs
        // (enable_removal_reporting), which a removal then reports.
        bool m_removal_reporting{false};

        handle_pool<d3d12_buffer> m_buffers;
        handle_pool<d3d12_texture> m_textures;
        handle_pool<d3d12_sampler> m_samplers;
        handle_pool<d3d12_shader_module> m_shader_modules;
        handle_pool<d3d12_bind_group_layout> m_bind_group_layouts;
        handle_pool<d3d12_pipeline> m_pipelines;
        handle_pool<d3d12_bind_group> m_bind_groups;
        handle_pool<d3d12_query_set> m_query_sets;
        handle_pool<d3d12_memory_heap> m_memory_heaps;
        handle_pool<d3d12_render_target> m_render_targets;
        handle_pool<d3d12_acceleration_structure> m_acceleration_structures;

        D3D12MA::Allocator* m_allocator{nullptr};
        // Host-visible memory the GPU may also write: write-combined
        // system memory, and cached system memory for read-backs.
        D3D12MA::Pool* m_host_pool{nullptr};
        D3D12MA::Pool* m_readback_pool{nullptr};
        d3d12_transfer m_transfer;
        resource_state_tracker m_transfer_states{};
        d3d12_gpu_descriptor_heap m_view_heap;
        d3d12_gpu_descriptor_heap m_sampler_heap;
        d3d12_cpu_descriptor_heap m_view_cpu_heap;
        d3d12_cpu_descriptor_heap m_sampler_cpu_heap;
        sampler_cache m_sampler_cache;
        float m_texture_anisotropy{1.0f};
        // Sampler tables shared by the bind groups that name the same
        // samplers: the table and its number of users, by content.
        struct shared_sampler_table
        {
            d3d12_descriptor_range range{};
            uint32_t users{0};
        };
        std::unordered_map<uint64_t, shared_sampler_table> m_sampler_tables;
        std::array<texture, 4> m_default_textures{};
        D3D12_CPU_DESCRIPTOR_HANDLE m_null_cbv{0};
        D3D12_CPU_DESCRIPTOR_HANDLE m_null_srv{0};
        D3D12_CPU_DESCRIPTOR_HANDLE m_null_uav{0};
        buffer m_instance_index_buffer{};
        D3D12_VERTEX_BUFFER_VIEW m_instance_index_view{};
        // The scratch of the texture copies a placed footprint cannot take
        // directly (copy_scratch), and its size.
        buffer m_copy_scratch{};
        size_t m_copy_scratch_size{0};
        std::mutex m_host_region_mutex;
        memory_usage m_memory{};
        // The base level of each layer of a mipmapped texture, as uploaded,
        // kept until generate_mipmaps builds the chain from it on the CPU.
        std::unordered_map<uint64_t, std::vector<std::vector<std::byte>>> m_mip_sources;
        std::unordered_map<uint32_t, com_ptr<ID3D12CommandSignature>> m_draw_signatures;
        std::unordered_map<uint32_t, com_ptr<ID3D12CommandSignature>> m_mesh_signatures;
        d3d12_pipeline_cache m_pipeline_cache;
        // Held by what a parallel pass's secondaries reach from their
        // workers and may change: a pipeline's variants, a host-visible
        // buffer's region, the command signatures.
        std::recursive_mutex m_record_mutex;
        std::vector<attachment_formats> m_prewarm_formats;
        pipeline_compile_stats m_compile_stats{};

        std::mutex m_upload_mutex;
        upload_ring m_upload_ring;
        buffer m_upload_buffer{};
        std::byte* m_upload_data{nullptr};
        bool m_upload_full_logged{false};
    };
} // namespace rendering_engine::gpu::backend::d3d12
