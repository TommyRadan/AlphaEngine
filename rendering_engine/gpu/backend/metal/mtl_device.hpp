// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device.hpp
 * @brief @c mtl_device — the Metal implementation of @ref rendering_engine::gpu::device.
 *
 * Built on Apple's metal-cpp, so no Objective-C reaches the engine. The
 * device brings up the system default @c MTL::Device and one
 * @c MTL::CommandQueue, presents through the @c CAMetalLayer of the
 * window's Metal view (@ref surface_desc::create_metal_view), and keeps
 * @ref frames_in_flight frames queued at once.
 *
 * @section mtl_frames Frames and deferred destruction
 *
 * A frame's work is every command buffer committed from its
 * @c begin_frame up to the next one, start-up and between-frame work
 * included; the queue runs them in order, so waiting for the frame's
 * last command buffer waits for all of it. @c begin_frame waits for the
 * frame that last used the slot it is about to record into, then
 * releases what was destroyed while that frame (or an earlier one) could
 * still read it. A destroyed Metal object is stamped with the number of
 * the frame being recorded (or the last one, between frames) and kept
 * until that frame has completed.
 *
 * @section mtl_states Resource states
 *
 * Metal tracks hazards itself for resources created with the default
 * hazard-tracking mode, which every resource of this backend uses, so
 * the states the frame graph declares (@c command_encoder::enter_states)
 * need no barrier here and the encoder accepts and drops them.
 *
 * @section mtl_stage Coverage
 *
 * The device runs the whole renderer: every resource is created for real
 * (buffers in private memory, a @c stream_data one in shared memory,
 * written through the transfer batch; textures, samplers, memory heaps,
 * render targets; bind groups as argument buffers; graphics and compute
 * pipeline states from the engine's SPIR-V, mtl_shader_translate.hpp,
 * cached in a binary archive), and the encoders (mtl_command_encoder.hpp)
 * record every pass, draw, dispatch and copy. The bindless tier is off.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rendering_engine/gpu/backend/handle_pool.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_shader_translate.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/sampler_cache.hpp>
#include <rendering_engine/gpu/slab_allocator.hpp>
#include <rendering_engine/gpu/staging_pages.hpp>
#include <rendering_engine/gpu/upload_ring.hpp>

namespace MTL
{
    class AccelerationStructure;
    class AccelerationStructureDescriptor;
    class BinaryArchive;
    class BlitCommandEncoder;
    class Buffer;
    class CommandBuffer;
    class CommandQueue;
    class ComputePipelineState;
    class DepthStencilState;
    class Device;
    class Function;
    class Heap;
    class Library;
    class RasterizationRateMap;
    class RenderPipelineDescriptor;
    class RenderPipelineState;
    class Resource;
    class SamplerState;
    class Texture;
} // namespace MTL

namespace CA
{
    class MetalDrawable;
    class MetalLayer;
} // namespace CA

namespace NS
{
    class Object;
} // namespace NS

namespace rendering_engine::gpu::backend::metal
{
    struct mtl_buffer
    {
        // The Metal buffer and where this buffer's bytes start in it: a
        // block of a uniform page (@c block), or a buffer of its own at 0.
        MTL::Buffer* buffer{nullptr};
        size_t offset{0};
        std::optional<slab_allocator::block> block;
        size_t size{0};
        buffer_usage usage{0};
        buffer_usage_hint hint{buffer_usage_hint::static_data};
    };

    struct mtl_texture
    {
        MTL::Texture* texture{nullptr};
        texture_descriptor descriptor{};
        uint32_t mip_levels{1};
        uint32_t layers{1};
        // The sampler the texture is read through when a bind group names
        // none, shared through the device's sampler cache.
        MTL::SamplerState* sampler{nullptr};
        // A view of each mip level, made the first time a bind group binds
        // the level as a storage texture.
        std::vector<MTL::Texture*> level_views;
        uint64_t memory_bytes{0};
        bool counted_as_target{false};
    };

    struct mtl_render_target
    {
        render_target_descriptor descriptor{};
        // The window's drawable, which the device acquires per frame.
        bool swapchain{false};
        // The textures of the allocated attachments, released with the target.
        std::vector<texture> owned;
    };

    struct mtl_sampler
    {
        MTL::SamplerState* state{nullptr};
    };

    struct mtl_shader_module
    {
        shader_stage stage{shader_stage::vertex};
        std::vector<uint32_t> spirv;
    };

    struct mtl_bind_group_layout
    {
        bind_group_layout_descriptor descriptor{};
        argument_layout arguments{};
    };

    // The stride of each vertex buffer slot a pipeline state is built for.
    using vertex_strides = std::array<uint32_t, max_vertex_buffers>;

    // One compiled form of a graphics pipeline, for one set of attachment
    // formats and vertex strides (Metal bakes the strides into the state,
    // so a pass that overrides one draws with a variant of its own).
    struct mtl_pipeline_variant
    {
        attachment_formats formats{};
        vertex_strides strides{};
        MTL::RenderPipelineState* state{nullptr};
        // The buffer indices below 32 each function of the state reads, as
        // Metal's reflection of the state reports them.
        uint32_t vertex_buffer_indices{0};
        uint32_t fragment_buffer_indices{0};
        uint32_t object_buffer_indices{0};
        uint32_t mesh_buffer_indices{0};
        // The drawable's pixel format (an MTL::PixelFormat value) the
        // variant was built for, when @c formats targets the swapchain;
        // 0 (MTL::PixelFormatInvalid) otherwise.
        uint64_t drawable_format{0};
    };

    struct mtl_pipeline
    {
        bool compute{false};
        pipeline_descriptor descriptor{};
        // The vertex buffers the vertex descriptor declares: the
        // descriptor's, one per slot with its stride and step, holding the
        // attributes the vertex function reads (gpu::select_vertex_input).
        std::vector<vertex_buffer_layout> vertex_input;
        // The argument layout of each bind group, captured at creation.
        std::array<std::optional<argument_layout>, max_bind_groups> groups{};
        MTL::Function* vertex{nullptr};
        MTL::Function* fragment{nullptr};
        // A mesh pipeline's functions: its task stage as an object
        // function (none without one) and its mesh stage, with the threads
        // of a threadgroup of each and the payload the object function
        // hands the mesh threadgroups it launches.
        bool mesh_pipeline{false};
        MTL::Function* object{nullptr};
        MTL::Function* mesh{nullptr};
        std::array<uint32_t, 3> object_threads{1, 1, 1};
        std::array<uint32_t, 3> mesh_threads{1, 1, 1};
        uint32_t payload_size{0};
        std::vector<mtl_pipeline_variant> variants;
        MTL::DepthStencilState* depth_stencil{nullptr};
        MTL::ComputePipelineState* compute_state{nullptr};
        // A compute pipeline's shader, for hot reload.
        shader_module compute_shader{};
        std::array<uint32_t, 3> workgroup_size{1, 1, 1};
        // A function reads the sizes of runtime-sized buffers.
        bool needs_buffer_sizes{false};
        // The buffer indices below 32 each function takes (msl_shader::buffer_indices),
        // which a pass binds for it and nothing else.
        uint32_t vertex_buffer_indices{0};
        uint32_t fragment_buffer_indices{0};
        uint32_t compute_buffer_indices{0};
        uint32_t object_buffer_indices{0};
        uint32_t mesh_buffer_indices{0};
    };

    // A resource an argument buffer refers to, which a pass makes resident
    // before it reads the group.
    struct mtl_bound_resource
    {
        MTL::Resource* resource{nullptr};
        bool written{false};
        shader_stages stages{0};
    };

    struct mtl_bind_group
    {
        bind_group_layout layout{};
        // The argument buffer and where the group's arguments start in it:
        // a block of an argument page (@c block), or a buffer of the
        // group's own for arguments larger than a block.
        MTL::Buffer* arguments{nullptr};
        size_t arguments_offset{0};
        std::optional<slab_allocator::block> block;
        // The arguments' first byte in the buffer's memory, which also tells
        // one bound group from another.
        std::byte* argument_data{nullptr};
        uint32_t dynamic_count{0};
        std::vector<mtl_bound_resource> resources;
        // The acceleration structures the group binds, by handle id, with
        // the stages that read them: the bottom-level structures a
        // top-level one names change with each build, so they are made
        // resident from its current build when the group is bound
        // (mtl_device::acceleration_structure_residents).
        std::vector<std::pair<uint64_t, shader_stages>> acceleration_structures;
    };

    struct mtl_acceleration_structure
    {
        // The descriptor it was created from: a bottom-level build reads
        // its geometry, a top-level one its capacity, both its flags.
        acceleration_structure_descriptor descriptor;
        MTL::AccelerationStructure* structure{nullptr};
        // Sized for the larger of a build and a refit; none for a
        // compacted structure that cannot be refit.
        MTL::Buffer* scratch{nullptr};
        // A top-level structure's instances, one region of max_instances
        // records per frame slot, in shared memory.
        MTL::Buffer* instances{nullptr};
        uint64_t instance_region_stride{0};
        // The bottom-level structures the last top-level build named, in
        // the order its instances index them; the structure reads them, so
        // a pass that traces it makes each resident.
        std::vector<MTL::AccelerationStructure*> bottom_levels;
        uint32_t built_instances{0};
        bool built{false};
        // With acceleration_structure_allow_compaction: the four bytes the
        // build writes the compacted size to, the command buffer that
        // writes them (retained until read), and the size once read.
        MTL::Buffer* compacted_size_buffer{nullptr};
        MTL::CommandBuffer* compaction_commands{nullptr};
        uint64_t compacted_size{0};
        uint64_t memory_bytes{0};
    };

    struct mtl_query_set
    {
        uint32_t count{0};
    };

    struct mtl_memory_heap
    {
        MTL::Heap* heap{nullptr};
        uint64_t size{0};
    };

    class mtl_device final : public device
    {
    public:
        mtl_device();
        ~mtl_device() override;

        mtl_device(const mtl_device&) = delete;
        mtl_device& operator=(const mtl_device&) = delete;

        void init(const surface_desc& surface, uint32_t frames_in_flight) override;
        void quit() override;

        texture_usage format_support(texture_format format) const override;

        buffer create_buffer(const buffer_descriptor& descriptor) override;
        texture create_texture(const texture_descriptor& descriptor) override;
        texture_memory_requirements texture_memory(const texture_descriptor& descriptor) override;
        memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) override;
        memory_usage memory_stats() const override;
        void set_texture_anisotropy(float level) override;
        float texture_anisotropy() const noexcept override
        {
            return m_anisotropy;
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

        // Acceleration structures (mtl_device_acceleration_structure.cpp).
        acceleration_structure
        create_acceleration_structure(const acceleration_structure_descriptor& descriptor) override;
        uint64_t acceleration_structure_compacted_size(acceleration_structure source) override;
        acceleration_structure create_compacted_acceleration_structure(acceleration_structure source) override;
        void destroy(memory_heap handle) override;

        void set_debug_name(buffer handle, const char* name) override;
        void set_debug_name(texture handle, const char* name) override;
        void set_debug_name(pipeline handle, const char* name) override;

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
        texture render_target_color_texture(render_target handle, uint32_t index) override;
        texture render_target_depth_texture(render_target handle) override;

        bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) override;

        uint32_t frames_in_flight() const noexcept override;
        uint32_t frame_slot() const noexcept override;
        void begin_frame() override;
        void end_frame() override;

        std::unique_ptr<command_encoder> create_command_encoder() override;
        void submit(std::unique_ptr<command_encoder> encoder) override;

        std::unique_ptr<overlay_renderer> create_overlay_renderer() override;

        texture placeholder_texture(texture_dimension dimension) const noexcept override;

        bool map_rasterization_rate(const rasterization_rate_map& map, rasterization_rate_layout& layout) override;

#if defined(ALPHAENGINE_TOOLS)
        bool reload_shader_modules(const std::vector<shader_module_update>& updates) override;
        bool shader_module_live(shader_module module) override;
#endif

        // -- Backend-internal, for the encoders --------------------------

        MTL::Device* native_device() const noexcept
        {
            return m_device;
        }

        MTL::CommandQueue* queue() const noexcept
        {
            return m_queue;
        }

        // The rate map made from @p map, from the cache of the last few
        // made (@ref m_rate_maps); null for a map that is not valid or one
        // Metal refuses. Main thread only, as a render pass begins.
        MTL::RasterizationRateMap* rate_map(const rasterization_rate_map& map);

        // Whether @p handle is the swapchain target.
        bool is_swapchain(render_target handle) const noexcept
        {
            return handle.valid() && handle == m_swapchain_target;
        }

        // The texture of this frame's drawable, acquired on the first
        // call of the frame; null while the swapchain is suspended or no
        // drawable could be had (the pass then records nothing).
        MTL::Texture* acquire_drawable();

        // The depth plane of the swapchain target.
        MTL::Texture* swapchain_depth() const noexcept
        {
            return m_swapchain_depth;
        }

        // Commit @p command_buffer (owned by the caller, which releases it
        // afterwards) as part of the current frame's work.
        void commit(MTL::CommandBuffer* command_buffer);

        // Release @p object once every frame that could still use it has
        // completed.
        void release_deferred(NS::Object* object);

        // Encode on @p commands a build or refit of the bottom-level
        // structure @p target from its geometry. Metal tracks the hazards
        // of every resource the device made, so nothing else is recorded.
        void encode_bottom_level_build(MTL::CommandBuffer* commands,
                                       acceleration_structure target,
                                       acceleration_structure_build_mode mode);
        // The same for the top-level structure @p target over @p instances.
        void encode_top_level_build(MTL::CommandBuffer* commands,
                                    acceleration_structure target,
                                    std::span<const acceleration_structure_instance> instances,
                                    acceleration_structure_build_mode mode);
        // Encode the compacting copy of @p source into @p target.
        void encode_acceleration_structure_compaction(MTL::CommandBuffer* commands,
                                                      acceleration_structure target,
                                                      acceleration_structure source);
        // Appends to @p out every structure @p group binds and, for a
        // top-level one, the bottom-level structures its last build names,
        // each read by the stages of its slot.
        void acceleration_structure_residents(const mtl_bind_group& group, std::vector<mtl_bound_resource>& out);

        const mtl_buffer* lookup_buffer(buffer handle) const
        {
            return m_buffers.lookup(handle.id);
        }

        mtl_texture* lookup_texture(texture handle)
        {
            return m_textures.lookup(handle.id);
        }

        const mtl_render_target* lookup_render_target(render_target handle) const
        {
            return m_render_targets.lookup(handle.id);
        }

        mtl_pipeline* lookup_pipeline(pipeline handle)
        {
            return m_pipelines.lookup(handle.id);
        }

        const mtl_bind_group* lookup_bind_group(bind_group handle) const
        {
            return m_bind_groups.lookup(handle.id);
        }

        // The attachment formats of a pass over @p target.
        attachment_formats target_formats(const mtl_render_target& target, bool use_depth) const;

        // The variant of @p record for @p formats and @p strides, compiled
        // now when no earlier call compiled it (counted as a compile while
        // recording), as a copy a thread may keep; its state is null, with
        // the reason logged, when it cannot be compiled.
        mtl_pipeline_variant
        pipeline_variant(mtl_pipeline& record, const attachment_formats& formats, const vertex_strides& strides);

        // A view of mip level @p level of @p record, for a storage binding.
        MTL::Texture* level_view(mtl_texture& record, uint32_t level);

        // Commits the uploads and copies queued so far ahead of the work
        // committed next.
        void flush_transfers();

        // Counts a render pass opened on @p target in the frame's
        // statistics; false, counting nothing, for a target that is not
        // live.
        bool note_render_pass_opened(render_target target);

        // Adds draws to the frame's statistics.
        void note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices);

        bool debug_labels() const noexcept
        {
            return m_features.debug_labels;
        }

    private:
        // What the frame recorded, logged for the first frames.
        struct frame_stats
        {
            uint32_t passes_offscreen{0};
            uint32_t passes_swapchain{0};
            uint32_t draws{0};
            uint32_t draws_indexed{0};
            uint32_t vertices{0};
            uint32_t indices{0};
        };

        // The frames whose statistics are logged, as the Vulkan backend logs
        // its first ones, so the two can be compared.
        static constexpr uint64_t k_diagnostic_frames = 3;

        // The staging memory uploads are copied through: pages of this many
        // bytes, each upload at an offset a buffer-to-texture copy accepts
        // for every format.
        static constexpr size_t k_staging_page_size = size_t{4} << 20;
        static constexpr size_t k_staging_alignment = 256;

        // The pages bind groups' arguments are placed in, and the sizes of
        // their blocks: offsets a multiple of 256 bytes, which a constant
        // buffer binding takes on every Mac GPU family.
        static constexpr size_t k_argument_page_size = size_t{64} << 10;
        static constexpr size_t k_argument_min_block = 256;
        static constexpr size_t k_argument_max_block = 4096;

        // A block of an argument or uniform page, freed into @c slabs once
        // the frame that last used it has completed.
        struct slab_garbage
        {
            uint64_t frame{0};
            slab_allocator* slabs{nullptr};
            slab_allocator::block block;
        };

        // Where an upload's bytes wait for the transfer batch's blit.
        struct staging_slice
        {
            MTL::Buffer* buffer{nullptr};
            size_t offset{0};
        };

        struct garbage
        {
            uint64_t frame{0};
            NS::Object* object{nullptr};
        };

        // Helpers of mtl_device_acceleration_structure.cpp.
        void release_acceleration_structure(mtl_acceleration_structure& record);
        // A descriptor of @p record's geometry (bottom level) or of
        // @p instance_count instances (top level), autoreleased; null on a
        // buffer that no longer exists.
        MTL::AccelerationStructureDescriptor*
        describe(const mtl_acceleration_structure& record, uint32_t instance_count, uint64_t instance_offset);

        void create_swapchain_depth();
        void release_completed(uint64_t completed_frame);
        void wait_idle();

        // The blit encoder of the open transfer batch, which
        // @ref flush_transfers commits ahead of the next command buffer.
        MTL::BlitCommandEncoder* transfer_encoder();
        // @p size bytes of @p data in shared memory: a slice of a staging
        // page (@ref m_staging), or, for an upload larger than a page, a
        // buffer of its own released once the frame that copies from it
        // has completed. A null buffer when no memory could be had.
        staging_slice staging_buffer(const void* data, size_t size);
        // Whether a buffer @p descriptor describes is placed in a uniform
        // page: a private buffer read only as a uniform buffer and written
        // only by copies, of at most a block, which no vertex, index,
        // indirect or storage binding and no host access reaches.
        static bool sub_allocated(const buffer_descriptor& descriptor) noexcept;
        // Copies tightly packed texels into a region of @p record.
        bool upload_region(mtl_texture& record,
                           uint32_t level,
                           uint32_t layer,
                           uint32_t x,
                           uint32_t y,
                           uint32_t z,
                           uint32_t width,
                           uint32_t height,
                           uint32_t depth,
                           const void* data,
                           size_t size);
        MTL::SamplerState* cached_sampler(const sampler_descriptor& descriptor);
        void create_placeholders();
        void release_texture(mtl_texture& record);

        // The function of @p module's entry point under the bind groups of
        // @p groups; null, with the reason logged, when it cannot be built.
        MTL::Function* make_function(const mtl_shader_module& module,
                                     const std::array<std::optional<argument_layout>, max_bind_groups>& groups,
                                     msl_shader* info);
        // A mesh pipeline's object function from @p task (none when it is
        // null) and its mesh function from @p mesh, with their threadgroup
        // sizes, buffer indices and payload, under @p record's groups;
        // false, with the reason logged, when one cannot be built.
        bool make_mesh_functions(mtl_pipeline& record, const mtl_shader_module* task, const mtl_shader_module& mesh);
        MTL::RenderPipelineState*
        compile_variant(mtl_pipeline& record, const attachment_formats& formats, const vertex_strides& strides);
        // compile_variant for a mesh pipeline, which has no vertex strides.
        MTL::RenderPipelineState* compile_mesh_variant(mtl_pipeline& record, const attachment_formats& formats);
        // The strides @p record's descriptor gives its vertex buffers.
        static vertex_strides descriptor_strides(const mtl_pipeline& record);
        void release_pipeline(mtl_pipeline& record);
        void open_archive();
        void save_archive();

        MTL::Device* m_device{nullptr};
        MTL::CommandQueue* m_queue{nullptr};

        // The window's Metal view and its layer, which the view owns.
        surface_desc m_surface{};
        void* m_view{nullptr};
        // At a frame top: give the layer the pixel format, colour space and
        // extended dynamic range of the requested display encoding when the
        // request changed.
        void apply_display_output();
        // Sets the layer up to present in @p encoding.
        void configure_layer(display_encoding encoding);

        CA::MetalLayer* m_layer{nullptr};
        // The layer's pixel format (an MTL::PixelFormat value) and the
        // encoding it presents in, which init and apply_display_output
        // set; the format follows the encoding.
        uint64_t m_drawable_format{0};
        display_encoding m_display_encoding{display_encoding::sdr};
        display_encoding m_applied_display_encoding{display_encoding::sdr};
        uint32_t m_width{0};
        uint32_t m_height{0};
        MTL::Texture* m_swapchain_depth{nullptr};
        render_target m_swapchain_target{};
        // The drawable acquired this frame, retained until it is presented.
        CA::MetalDrawable* m_drawable{nullptr};

        uint32_t m_frames_in_flight{1};
        uint32_t m_frame_slot{0};
        // Frames begun so far; frame n records into slot n % m_frames_in_flight.
        uint64_t m_frame_number{0};
        bool m_frame_open{false};
        frame_stats m_frame_stats{};
        std::mutex m_stats_mutex;
        // The last command buffer committed, retained, and for each slot the
        // last command buffer of the frame that last recorded into it.
        MTL::CommandBuffer* m_last_committed{nullptr};
        std::array<MTL::CommandBuffer*, max_frames_in_flight> m_slot_last{};
        std::array<uint64_t, max_frames_in_flight> m_slot_frame{};
        std::vector<garbage> m_garbage;
        std::vector<slab_garbage> m_slab_garbage;

        // The per-frame upload buffer (@ref allocate_upload).
        buffer m_upload_buffer{};
        std::byte* m_upload_mapped{nullptr};
        upload_ring m_upload_ring;
        std::mutex m_upload_mutex;

        // The staging pages (rendering_engine/gpu/staging_pages.hpp), a
        // shared buffer each, in the order they were made; the serial of the
        // last transfer batch committed, and of the last one completed,
        // which the batch's completion handler writes.
        staging_pages m_staging{k_staging_page_size, k_staging_alignment};
        std::vector<MTL::Buffer*> m_staging_buffers;
        uint64_t m_transfer_serial{0};
        std::atomic<uint64_t> m_transfer_completed{0};

        // The argument pages (rendering_engine/gpu/slab_allocator.hpp), a
        // shared buffer each, by page index.
        slab_allocator m_argument_slabs{k_argument_page_size, k_argument_min_block, k_argument_max_block};
        std::vector<MTL::Buffer*> m_argument_pages;

        // The uniform pages: private buffers, by page index, that a small
        // uniform buffer (@ref sub_allocated) is placed in, in blocks of the
        // argument pages' sizes.
        slab_allocator m_uniform_slabs{k_argument_page_size, k_argument_min_block, k_argument_max_block};
        std::vector<MTL::Buffer*> m_uniform_pages;

        handle_pool<mtl_buffer> m_buffers;
        // The bytes of the live buffers, by @ref buffer_memory_category.
        uint64_t m_mesh_bytes{0};
        uint64_t m_buffer_bytes{0};
        handle_pool<mtl_texture> m_textures;
        handle_pool<mtl_render_target> m_render_targets;
        handle_pool<mtl_sampler> m_samplers;
        handle_pool<mtl_shader_module> m_shader_modules;
        handle_pool<mtl_bind_group_layout> m_bind_group_layouts;
        handle_pool<mtl_pipeline> m_pipelines;
        handle_pool<mtl_bind_group> m_bind_groups;
        handle_pool<mtl_query_set> m_query_sets;
        handle_pool<mtl_memory_heap> m_memory_heaps;
        handle_pool<mtl_acceleration_structure> m_acceleration_structures;

        // The open transfer batch: uploads, mip generation and the copies a
        // texture's creation needs, in one command buffer.
        MTL::CommandBuffer* m_transfer_commands{nullptr};
        MTL::BlitCommandEncoder* m_transfer_blit{nullptr};

        sampler_cache m_sampler_cache;
        // The 1x1 textures an empty texture slot reads: 2D, cube, 2D array, 3D.
        std::array<texture, 4> m_placeholders{};
        // Compiled MSL, keyed by its source, shared by every pipeline whose
        // stage translates to the same source.
        std::unordered_map<std::string, MTL::Library*> m_libraries;
        // The rate maps made last, most recently used first, each with the
        // description it was made from; one past the cache's size is
        // released once the frames that may use it are done.
        struct cached_rate_map
        {
            rasterization_rate_map description;
            uint64_t hash{0};
            MTL::RasterizationRateMap* map{nullptr};
        };
        std::vector<cached_rate_map> m_rate_maps;
        // The pipeline cache: a binary archive in the shader cache directory.
        MTL::BinaryArchive* m_archive{nullptr};
        std::string m_archive_path;
        // The key the archive is shared under: the device and the OS version, which its pipelines are only good for.
        std::string m_archive_key;
        bool m_archive_dirty{false};
        std::vector<attachment_formats> m_prewarm;
        pipeline_compile_stats m_compile_stats{};
        // Serialises the variant lookups and compiles of the secondary
        // encoders of a parallel pass, which record on several threads.
        std::mutex m_variant_mutex;

        uint64_t m_render_target_bytes{0};
        uint64_t m_texture_bytes{0};
        uint64_t m_heap_bytes{0};

        float m_anisotropy{1.0f};
        bool m_initialized{false};
    };
} // namespace rendering_engine::gpu::backend::metal
