// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file device.hpp
 * @brief @c gpu::device — the backend-agnostic resource and command
 *        factory.
 *
 * Owned by @ref runtime::engine through @c eng.gpu and constructed via
 * @ref create_device. Every renderable, renderer and frame driver in
 * the engine talks to this interface and never to backend-native types.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/bindless.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/rasterization_rate.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/surface.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/gpu/webgpu_limits.hpp>

namespace core
{
    struct job_pool;
}

namespace rendering_engine::gpu
{
    // Backends supported by @ref create_device. The engine picks one
    // from @c rendering_engine::graphics_settings::backend at construction.
    enum class backend_type
    {
        vulkan,
        // Direct3D 12, built on Windows only.
        d3d12,
        // Metal, built for Apple platforms only.
        metal,
        // No GPU at all, in every build: a device that hands out handles and
        // keeps what is written to its buffers but draws nothing, which a
        // headless engine (a dedicated server) runs on
        // (backend/null/null_device.hpp).
        null,
        webgpu,
    };

    // What the caller chooses about a device before it comes up, read by
    // @ref create_device. A backend ignores what it has no use for.
    struct device_options
    {
        // Render on the API's software rasterizer instead of a hardware
        // adapter: WARP on Direct3D 12, for a machine with no GPU (a CI
        // runner).
        bool software_adapter{false};

        // The limits the WebGPU device asks of its adapter: all it has, the
        // desktop tier's (each clamped to the adapter's), or WebGPU's
        // defaults with no optional feature.
        webgpu_tier webgpu_limits{webgpu_tier::adapter};

        debug_layer_mode debug_layer{debug_layer_mode::automatic};
    };

    // What the device renders on, filled by the backend during @c init and
    // read through @ref device::info: what a frame's time on this device
    // stands for, such as a time budget a script checks.
    struct device_info
    {
        // The API the device renders through.
        backend_type backend{backend_type::vulkan};
        // A software rasterizer (WARP on Direct3D 12, lavapipe on Vulkan)
        // rather than a GPU: the frame's GPU work runs on the CPU, beside
        // the engine's own threads.
        bool software{false};
        // The API's validation checks every call: the Direct3D 12 debug
        // layer, the Khronos validation layer the engine enables in a tools
        // build, or Metal's API validation (@c MTL_DEBUG_LAYER).
        bool validation{false};
    };

    // What the device can do, filled by the backend during @c init
    // from the physical device it brought up and read through
    // @ref device::features. Every flag is a hard gate:
    // consumers ask before they rely on the feature, and a backend
    // that lacks it either degrades (a wireframe material rasterises
    // filled, multi-draw indirect unrolls, anisotropy is ignored) or
    // refuses (a pipeline with an ungranted stage). The Vulkan backend
    // requests each optional core feature only when the physical
    // device reports it and records the grant here.
    struct device_features
    {
        // Compute pipelines and storage bindings.
        bool compute{false};
        // A queue of its own runs async compute (@ref device::submit_async):
        // a dedicated compute queue, or a second graphics queue. Without
        // one, async compute encoders run on the graphics queue, with the
        // same synchronisation.
        bool async_compute{false};
        // @c draw_indexed_indirect; @c multi_draw_indirect adds a draw
        // count above one per call.
        bool indirect_draw{false};
        bool multi_draw_indirect{false};
        // @c draw_indexed_indirect_count takes its draw count from a buffer
        // (Vulkan 1.2's drawIndirectCount). Without it the call issues every
        // record up to its maximum, which the caller keeps zero-instance past
        // the count.
        bool draw_indirect_count{false};
        // An indirect record's first instance is honoured, which the GPU
        // culling names each record's draw by. WebGPU's is the optional
        // indirect-first-instance; without it a record with a first
        // instance above 0 draws nothing, and the culling writes each
        // record at its own slot and names its draw by a pushed index.
        bool indirect_first_instance{true};
        bool geometry_shader{false};
        bool tessellation_shader{false};
        // @c polygon_mode::line / @c point (Vulkan's fillModeNonSolid).
        bool fill_mode_non_solid{false};
        // @c sampler_descriptor::max_anisotropy above 1.
        bool sampler_anisotropy{false};
        // @c depth_bias_state::clamp (Vulkan's depthBiasClamp).
        bool depth_bias_clamp{false};
        // Differing @c pipeline_descriptor::attachment_blend entries
        // (Vulkan's independentBlend).
        bool independent_blend{false};
        // @c command_encoder::write_timestamp produces readable ticks.
        bool timestamp_queries{false};
        // Debug groups and object names reach a debugger / the driver's
        // debug output (VK_EXT_debug_utils enabled).
        bool debug_labels{false};
        // The device runs on a layered implementation
        // (VK_KHR_portability_subset — MoltenVK). Informational.
        bool portability_subset{false};
        // The image-based-lighting tables can be convolved on the GPU:
        // compute pipelines writing storage images into specific
        // cube-map mip levels, plus a real mip chain to sample. The IBL
        // builder falls back to the CPU convolution when it is false.
        bool compute_prefilter{false};
        // The bindless tier (gpu/bindless.hpp): device-wide texture and
        // sampler tables a shader indexes, through
        // @c device::bindless_bind_group. Vulkan's descriptor indexing.
        bool bindless{false};
        // A vertex stage's vertex index (SV_VertexID) of an indexed draw
        // counts the draw's base vertex, as Vulkan's and Metal's do;
        // Direct3D 12's is the index alone. A shader that indexes a buffer
        // by it takes the difference into account (the baked lighting's
        // lightmap UVs, lighting/baked_lighting.hpp).
        bool vertex_index_includes_base_vertex{true};
        // A vertex stage's PointSize sizes the points it draws, and the
        // fragment stage reads its place on the sprite (Vulkan's
        // largePoints, and Metal). Without it a point draws one pixel.
        bool point_size{false};
        // Acceleration structures and inline ray queries from compute and
        // pixel shaders (gpu/acceleration_structure.hpp): Vulkan's
        // VK_KHR_acceleration_structure with VK_KHR_ray_query, Direct3D
        // 12's raytracing tier 1.1 with shader model 6.5, Metal's
        // supportsRaytracing. Without
        // it no structure is created and a caller takes its fallback.
        bool ray_query{false};
        // Mesh pipelines (@c pipeline_descriptor::mesh_shader, with an
        // optional task stage) and @c render_pass_encoder::draw_mesh_tasks:
        // Vulkan's VK_EXT_mesh_shader with both its task and mesh stages,
        // Direct3D 12's amplification and mesh shaders (shader model 6.5,
        // mesh shader tier 1), Metal's object and mesh functions (the Metal 3
        // family).
        // Without it a mesh pipeline is refused and a caller draws through
        // vertex pipelines.
        bool mesh_shader{false};
        // Variable-rate shading (shading_rate.hpp): a rate per draw
        // (@c render_pass_encoder::set_shading_rate), Vulkan's
        // pipelineFragmentShadingRate of VK_KHR_fragment_shading_rate,
        // Direct3D 12's variable-rate shading tier 1. Without it every
        // draw shades at full rate and the call does nothing.
        bool variable_rate_shading{false};
        // A rate per tile of the screen, from an @c r8_uint image of one
        // texel per @ref shading_rate_tile_size square of pixels
        // (@c render_pass_descriptor::shading_rate_image): Vulkan's
        // attachmentFragmentShadingRate, Direct3D 12's tier 2. Implies
        // @ref variable_rate_shading.
        bool shading_rate_image{false};
        // The side, in pixels, of the square a shading rate image's texel
        // covers; 0 without @ref shading_rate_image.
        uint32_t shading_rate_tile_size{0};
        // A frame may present twice (@ref device::present_intermediate):
        // the Vulkan and Direct3D 12 backends. Without it a frame presents
        // once, at @ref device::end_frame.
        bool intermediate_present{false};
        // Whether the rates above 2x2 (2x4, 4x2, 4x4) are there; a device
        // without them shades those at 2x2.
        bool shading_rate_4x4{false};
        // A render pass may draw through a rasterization rate map
        // (rasterization_rate.hpp, @c render_pass_descriptor::rasterization_rate):
        // Metal's, where the device supports a map of one layer. Without
        // it the map is ignored and @c device::map_rasterization_rate
        // returns false.
        bool rasterization_rate_map{false};
    };

    // Numeric limits of the device, filled beside @ref device_features.
    struct device_limits
    {
        uint32_t max_texture_size_2d{0};
        uint32_t max_texture_size_3d{0};
        uint32_t max_texture_size_cube{0};
        uint32_t max_array_layers{0};
        // Colour attachments one render target may carry (at least
        // @c max_color_attachments on supported hardware).
        uint32_t max_color_attachments{0};
        // Required alignment of a dynamic uniform / storage buffer
        // offset, for callers that sub-allocate one buffer.
        uint32_t uniform_buffer_offset_alignment{0};
        uint32_t storage_buffer_offset_alignment{0};
        // Multisample counts a colour / depth attachment may use (see
        // @ref sample_count_supported).
        sample_count_mask color_sample_counts{1};
        sample_count_mask depth_sample_counts{1};
        // Largest @c sampler_descriptor::max_anisotropy honoured.
        float max_anisotropy{1.0f};
        // Nanoseconds per timestamp tick (@c resolve_queries returns
        // ticks); 1.0 when timestamps are in nanoseconds already.
        float timestamp_period_ns{1.0f};
        uint32_t max_compute_workgroup_count[3]{0, 0, 0};
        uint32_t max_compute_workgroup_invocations{0};
        // Bytes of one storage buffer a binding may reach (Vulkan's
        // maxStorageBufferRange); 0 when the backend does not say.
        uint64_t max_storage_buffer_range{0};
        // Bytes of push constants a pipeline may declare (Vulkan's
        // maxPushConstantsSize); never below @c min_push_constants_size,
        // which a device must offer to be brought up.
        uint32_t max_push_constants_size{0};
        // Slots in the bindless texture and sampler tables (0 without
        // @c device_features::bindless).
        uint32_t max_bindless_textures{0};
        uint32_t max_bindless_samplers{0};
        // Bindings of each kind one shader stage may reach (Vulkan's
        // maxPerStageDescriptor*, WebGPU's max*PerShaderStage); 0 when the
        // backend does not say. A pipeline over one is refused as it is
        // made (pipeline_limits.hpp).
        uint32_t max_sampled_textures_per_stage{0};
        uint32_t max_samplers_per_stage{0};
        uint32_t max_storage_buffers_per_stage{0};
        uint32_t max_storage_textures_per_stage{0};
        uint32_t max_uniform_buffers_per_stage{0};
        // Bytes of one buffer (Vulkan's maxBufferSize, WebGPU's
        // maxBufferSize) and of one uniform buffer binding; 0 when the
        // backend does not say.
        uint64_t max_buffer_size{0};
        uint64_t max_uniform_buffer_range{0};
    };

    // Timestamp queries a frame writes and later reads back. A set is
    // a fixed number of slots; @c command_encoder::write_timestamp
    // fills one, @c device::resolve_queries reads them.
    struct query_set_descriptor
    {
        uint32_t count{0};
    };

    // Top-level GPU device interface. All resource creation,
    // destruction and command recording flows through this struct.
    // Methods are main-thread-only — there is no internal locking. The
    // one exception is recording into the secondary encoders of a
    // parallel render pass (@c render_pass_encoder::begin_secondary), which
    // the backend makes safe from the job pool's workers while the main
    // thread waits on the fork; nothing else may touch the device in the
    // meantime.
    /**
     * @brief A slice of the device's per-frame upload buffer, from
     *        @ref device::allocate_upload.
     *
     * @c data points at @c size mapped, write-only bytes at @c offset in
     * @c buffer_handle: write them (sequentially; the memory may be
     * uncached, so never read it back) before the frame is submitted, and
     * bind them through a uniform-buffer slot with
     * @ref bind_group_layout_entry::has_dynamic_offset over
     * @ref device::upload_buffer, passing @c offset as the slot's dynamic
     * offset. The slice is valid for the frame it was allocated in only.
     */
    struct upload_allocation
    {
        buffer buffer_handle{};
        size_t offset{0};
        size_t size{0};
        void* data{nullptr};

        /// @brief Whether the allocation succeeded.
        bool valid() const noexcept
        {
            return data != nullptr;
        }

        /// @brief @c offset as the dynamic offset @c set_bind_group takes.
        uint32_t dynamic_offset() const noexcept
        {
            return static_cast<uint32_t>(offset);
        }
    };

    /// The memory a texture needs (see @ref device::texture_memory).
    struct texture_memory_requirements
    {
        uint64_t size{0};
        uint64_t alignment{1};
        /// The memory types that can back it, one bit each.
        uint32_t memory_type_bits{0};
    };

    /// A block of device memory to place textures in (see @ref device::create_memory_heap).
    struct memory_heap_descriptor
    {
        uint64_t size{0};
        uint64_t alignment{1};
        /// The memory types to choose from, one bit each.
        uint32_t memory_type_bits{0};
    };

    /// The most memory heaps a device reports in @ref memory_usage::heaps.
    constexpr uint32_t max_memory_heaps = 16;

    /// One memory heap of the device: how much of it the process holds and
    /// how much it may hold before allocations start to fail or to evict.
    struct memory_heap_budget
    {
        /// The heap is device-local (video memory on a discrete GPU).
        bool device_local{false};
        /// The heap's size.
        uint64_t size{0};
        /// Bytes of the heap this process uses, as the driver reports them
        /// (with VK_EXT_memory_budget), or the bytes allocated from it otherwise.
        uint64_t usage{0};
        /// Bytes of the heap this process can use, as the driver reports them
        /// (with VK_EXT_memory_budget), or an estimate from the heap's size.
        uint64_t budget{0};
    };

    /// The device memory the engine holds, by category, and the budget of
    /// every memory heap, as @ref device::memory_stats reports them.
    struct memory_usage
    {
        /// Bytes of textures with memory of their own that can be attached to a render target.
        uint64_t render_target_bytes{0};
        /// Bytes of every other texture with memory of its own.
        uint64_t texture_bytes{0};
        /// Bytes of the memory heaps (@ref memory_heap), shared by the textures placed in them.
        uint64_t heap_bytes{0};
        /// Bytes of vertex and index buffers (@ref buffer_memory_category).
        uint64_t mesh_bytes{0};
        /// Bytes of every other buffer: uniform, storage, indirect and copy buffers.
        uint64_t buffer_bytes{0};
        /// The device's memory heaps, the first @ref heap_count of them filled.
        std::array<memory_heap_budget, max_memory_heaps> heaps{};
        uint32_t heap_count{0};
        /// The budget figures come from the driver (VK_EXT_memory_budget)
        /// rather than from the allocator's own tally and the heaps' sizes.
        bool driver_budget{false};
    };

    /// The categories of device memory @ref memory_usage counts a buffer under.
    enum class buffer_memory_category
    {
        /// Vertex and index data: what @ref memory_usage::mesh_bytes counts.
        mesh,
        /// Everything else: what @ref memory_usage::buffer_bytes counts.
        other,
    };

    /// The category a buffer created for @p usage is counted under: a buffer
    /// a draw reads vertices or indices from is mesh memory, whatever else
    /// it is bound as.
    constexpr buffer_memory_category categorize_buffer(buffer_usage usage) noexcept
    {
        return (usage & (buffer_usage_vertex | buffer_usage_index)) != 0u ? buffer_memory_category::mesh
                                                                          : buffer_memory_category::other;
    }

    /// @brief Bytes in the per-frame upload buffer, shared by every frame in flight.
    constexpr size_t upload_buffer_size = size_t{1} << 20;

    struct ALPHA_API device
    {
        // Out-of-line virtual destructor: pins this class's vtable
        // and typeinfo to @c device.cpp instead of emitting them in
        // every translation unit that includes this header.
        virtual ~device();

        // Bring the backend up against the window @p surface describes,
        // with @p frames_in_flight frame slots (clamped to what the
        // backend supports; fixed for the device's lifetime, see
        // @ref frames_in_flight). Must be called once, while that window
        // is alive. Throws on failure.
        virtual void init(const surface_desc& surface, uint32_t frames_in_flight) = 0;

        // Tear the backend down. Resources still alive at this
        // point are released by the backend.
        virtual void quit() = 0;

        // -- Capabilities -------------------------------------------------

        // What this device can do and how much of it, valid after
        // @ref init. See @ref device_features / @ref device_limits.
        const device_features& features() const noexcept
        {
            return m_features;
        }

        const device_limits& limits() const noexcept
        {
            return m_limits;
        }

        // What the device renders on, valid after @ref init. See
        // @ref device_info.
        const device_info& info() const noexcept
        {
            return m_info;
        }

        // The uses (@ref texture_usage bits) a texture of @p format
        // supports on this device with optimal tiling: which formats
        // may be attached, sampled, written as storage images or
        // copied. Valid after @ref init.
        virtual texture_usage format_support(texture_format format) const = 0;

        // The code @ref create_shader_module takes
        // (@c shader_module_descriptor::code): SPIR-V by default, a DXIL
        // container on Direct3D 12. Shaders are compiled for it.
        virtual shader_target shader_code_target() const noexcept;

        // -- Resource creation --------------------------------------------

        virtual buffer create_buffer(const buffer_descriptor& descriptor) = 0;
        virtual texture create_texture(const texture_descriptor& descriptor) = 0;

        // The memory a texture of @p descriptor needs: what a heap range
        // has to hold for @c texture_descriptor::heap. A zero size when the
        // descriptor cannot be created.
        virtual texture_memory_requirements texture_memory(const texture_descriptor& descriptor) = 0;

        // A block of device memory textures are placed in
        // (@c texture_descriptor::heap), or an invalid handle when it
        // cannot be allocated. Destroyed, like every resource, once the
        // frames in flight that may use its textures have retired.
        virtual memory_heap create_memory_heap(const memory_heap_descriptor& descriptor) = 0;

        // The device memory held by the textures, heaps and buffers alive
        // now, by category, and the budget of every memory heap.
        virtual memory_usage memory_stats() const = 0;

        // The anisotropic-filtering level of the samplers baked onto
        // textures created with @c texture_descriptor::anisotropic, from
        // the next @ref create_texture on: the maximum number of samples
        // along the major axis of a texel footprint, 1 to turn it off.
        // Resolved through @ref effective_anisotropy against the device's
        // feature and limit. The engine sets it once after @ref init from
        // @c rendering_engine::graphics_settings::anisotropy; 1 until then.
        virtual void set_texture_anisotropy(float level) = 0;

        // The level @ref set_texture_anisotropy set, 1 until then: what a
        // standalone sampler that stands in for a surface texture's own (a
        // material map read through a sampler of its material's) asks for,
        // so it filters as the texture's own sampler would.
        virtual float texture_anisotropy() const noexcept = 0;

        // The level-of-detail bias of the samplers baked onto textures
        // created with @c texture_descriptor::anisotropic (the surface
        // textures: material maps, image assets), from the next
        // @ref create_texture on: a negative bias samples a sharper level
        // than the texel footprint asks for, as a temporal upscaler that
        // renders below the output resolution asks. The renderer sets it
        // once at init, to its temporal upscaler's
        // (@c rendering_engine::upscaler_mip_bias); 0 until then. Metal's
        // samplers carry no bias, so it changes nothing there.
        void set_texture_lod_bias(float bias) noexcept
        {
            m_texture_lod_bias = bias;
        }

        float texture_lod_bias() const noexcept
        {
            return m_texture_lod_bias;
        }

        virtual sampler create_sampler(const sampler_descriptor& descriptor) = 0;
        virtual shader_module create_shader_module(const shader_module_descriptor& descriptor) = 0;
        virtual bind_group_layout create_bind_group_layout(const bind_group_layout_descriptor& descriptor) = 0;
        // A graphics pipeline. Its native variants are compiled ahead of
        // the draw: for every set of @c pipeline_descriptor::attachments,
        // or, when it names none, for every entry of the pre-warm list it
        // fits (@ref pipeline_prewarms_for), asynchronously on the job
        // pool when one is set. A pass that binds it into formats still
        // compiling finishes that compile itself; one that binds it into
        // formats nothing named compiles the variant then.
        virtual pipeline create_pipeline(const pipeline_descriptor& descriptor) = 0;
        virtual pipeline create_compute_pipeline(const compute_pipeline_descriptor& descriptor) = 0;

        // Add @p formats to the pre-warm list: the attachment formats the
        // passes that draw pipelines they do not create (material
        // pipelines) render into. Every live pipeline that names no
        // formats of its own and fits them (@ref pipeline_prewarms_for)
        // is compiled for them, and so is every such pipeline created
        // later. Adding a set already on the list does nothing.
        virtual void prewarm_attachment_formats(const attachment_formats& formats) = 0;

        // The job pool ahead-of-draw compiles run on; null (the default)
        // compiles them on the calling thread, still ahead of the draw.
        // The pool must outlive the device's use of it: set null before
        // the pool goes, which finishes every compile it was handed.
        virtual void set_pipeline_compile_jobs(core::job_pool* jobs) = 0;

        // Counters of the graphics pipeline variants compiled so far
        // (see @ref pipeline_compile_stats).
        virtual pipeline_compile_stats compile_stats() const = 0;
        virtual bind_group create_bind_group(const bind_group_descriptor& descriptor) = 0;

        // A set of timestamp queries (see @ref query_set_descriptor).
        // Returns an invalid handle, with the reason logged, on a
        // device without @c device_features::timestamp_queries.
        virtual query_set create_query_set(const query_set_descriptor& descriptor) = 0;

        // -- Resource destruction -----------------------------------------

        virtual void destroy(buffer handle) = 0;
        virtual void destroy(texture handle) = 0;
        virtual void destroy(sampler handle) = 0;
        virtual void destroy(shader_module handle) = 0;
        virtual void destroy(bind_group_layout handle) = 0;
        virtual void destroy(pipeline handle) = 0;
        virtual void destroy(bind_group handle) = 0;
        virtual void destroy(query_set handle) = 0;
        virtual void destroy(acceleration_structure handle) = 0;
        virtual void destroy(memory_heap handle) = 0;

        // -- Debug names --------------------------------------------------

        // Label a resource for graphics debuggers and the driver's
        // debug output (@c vkSetDebugUtilsObjectNameEXT when
        // @c VK_EXT_debug_utils is enabled). No-ops by default and on a
        // device without @c device_features::debug_labels; a backend
        // overrides the ones it can label.
        virtual void set_debug_name(buffer handle, const char* name);
        virtual void set_debug_name(texture handle, const char* name);
        virtual void set_debug_name(sampler handle, const char* name);
        virtual void set_debug_name(pipeline handle, const char* name);
        virtual void set_debug_name(render_target handle, const char* name);

        // -- Resource updates ---------------------------------------------

        // Overwrite a region of @p buffer with @p size bytes from @p
        // data, starting at @p offset. Every later read of the buffer
        // by the GPU — in this frame or a later one — sees the new
        // bytes, and a frame still executing keeps the ones it was
        // recorded against: a backend with several frames in flight
        // keeps one copy of a @c dynamic_data buffer per frame slot and
        // carries writes across the copies as each slot comes round, so
        // a buffer written once (a material parameter block) and one
        // rewritten every frame (a per-frame UBO, an instance stream)
        // both behave as a single buffer would. A @c static_data buffer
        // is written through a staging copy that is queued ahead of the
        // frame; a @c stream_data buffer is written in place (see
        // @c buffer_usage_hint).
        virtual void write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset = 0) = 0;

        // Copy @p size bytes at @p offset of @p buffer_handle, a
        // @c stream_data buffer the GPU wrote (a copy into it), into
        // @p out. The read does not wait: the caller reads only what a
        // frame that has finished wrote, such as the bytes a frame slot's
        // buffer took the last time that slot came round, read after
        // @ref begin_frame waited for it. Returns false, reading nothing,
        // for any other kind of buffer or a range past its end.
        virtual bool read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset = 0) = 0;

        // -- Per-frame uploads --------------------------------------------

        // The per-frame upload allocator: a linear ring over one
        // host-visible buffer of @ref upload_buffer_size bytes (see
        // gpu/upload_ring.hpp), for the constants a frame writes once and
        // reads during that frame: the per-view block, the lights, a
        // pass's parameters. It replaces a @c dynamic_data buffer per
        // block, which the backend replicates per frame slot and keeps
        // coherent by copying unwritten bytes between the copies; a slice
        // is written once and bound by offset instead.
        //
        // @ref allocate_upload reserves @p size bytes, aligned for a
        // uniform or storage binding, valid until the frame it was
        // allocated in has retired; call it between @ref begin_frame and
        // the frame's submits. It returns an invalid allocation (and
        // logs, once) when the ring is full: every frame in flight
        // together allocated more than the buffer holds. Thread-safe, so
        // a secondary recording lane may allocate too.
        virtual upload_allocation allocate_upload(size_t size) = 0;

        // The buffer every @ref allocate_upload slice lives in, fixed for
        // the device's lifetime: bind groups over it are built once and
        // rebound with each frame's offsets.
        virtual buffer upload_buffer() const noexcept = 0;

        // -- Bindless tier ------------------------------------------------

        // The device-wide texture and sampler tables of the bindless tier
        // (see gpu/bindless.hpp), when @c device_features::bindless is
        // set. A pipeline that indexes them lists
        // @ref bindless_bind_group_layout at group @c bindless_group, and
        // a pass binds @ref bindless_bind_group there. Both are invalid
        // without the feature; neither may be destroyed.
        virtual bind_group_layout bindless_bind_group_layout() const noexcept;
        virtual bind_group bindless_bind_group() const noexcept;

        // The 1x1 placeholder texture of @p dimension (2D or cube) a bind
        // group samples in place of a texture slot it leaves empty: opaque
        // white, so a material that tints an empty map shows its tint.
        // Invalid on a device that substitutes none. Its bindless slots
        // stand in the same way for an empty slot read through the bindless
        // tables.
        virtual texture placeholder_texture(texture_dimension dimension) const noexcept;

        // The slot of @p texture in the texture table, assigned when a
        // single-sampled texture with @c texture_usage_sampled is
        // created; @c invalid_bindless_index for any other texture, or
        // without the feature.
        virtual bindless_index texture_bindless_index(texture texture_handle) const;

        // The slot, in the sampler table, of the sampler @p texture_handle
        // is sampled through when a bind group names no other (the
        // texture's own sampling state); @c invalid_bindless_index
        // without the feature.
        virtual bindless_index texture_sampler_bindless_index(texture texture_handle) const;

        // The slot of the sampler @p sampler_handle names in the sampler
        // table; equal descriptors share one slot, as they share one
        // native sampler. @c invalid_bindless_index without the feature.
        virtual bindless_index sampler_bindless_index(sampler sampler_handle) const;

        // Upload pixel data for a 2D texture. @p data is expected to
        // match the @c format the texture was created with: tightly
        // packed rows of @c width texels covering the whole base level,
        // so @p size must be at least @c width * @c height * texel
        // bytes — a backend rejects (and logs) a short upload rather
        // than reading past @p data. A block-compressed texture takes
        // whole blocks (@ref texture_image_bytes). Required before the
        // texture is sampled.
        virtual void write_texture(texture texture_handle, const void* data, size_t size) = 0;

        // Upload @p size bytes of tightly packed texels into @p region
        // of a 2D or 2D-array texture — one mip level and one layer,
        // at an (x, y) offset, of the given extent — for sub-rect
        // updates (atlas glyphs, streamed tiles), hand-authored mip
        // levels and array layers. @p data is laid out like
        // @ref write_texture over @c region.width by @c region.height
        // texels. Returns false and uploads nothing when the region
        // does not fit the level / layer or @p size is too small.
        virtual bool write_texture_region(texture texture_handle,
                                          const texture_write_region& region,
                                          const void* data,
                                          size_t size) = 0;

        // Synchronous readback of @p region of @p texture_handle into
        // @p out as tightly packed texels of the texture's format
        // (@ref texture_region_bytes gives the size). Waits for every
        // submitted command that wrote the texture to complete, so it
        // is for tests, screenshots and tooling, not the frame loop:
        // a per-frame readback goes through
        // @c command_encoder::copy_texture_to_buffer into a host-visible
        // buffer instead. Returns false, with the reason logged, when
        // the region does not fit, @p size is too small, or the texture
        // was not created with @c texture_usage_copy_src.
        virtual bool
        read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size) = 0;

        // Upload pixel data for a 3D texture. @p data lays out the
        // full volume in slice-major order: each z slice is a 2D
        // image of @c width * @c height texels.
        virtual void write_texture_3d(texture texture_handle, const void* data, size_t size) = 0;

        // Upload pixel data for one face of a cube-map texture, laid out
        // like @ref write_texture: tightly packed texels of the texture's
        // format, so an @c rgba16_float face takes binary16 channels.
        virtual void write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size) = 0;

        // Generate the full mip chain for a previously uploaded
        // texture. The texture must have been created with
        // @c texture_descriptor::mipmaps == @c true, in a format that is
        // not block-compressed (those upload every level instead).
        virtual void generate_mipmaps(texture texture_handle) = 0;

        // -- Render targets -----------------------------------------------

        // Handle for the backbuffer / default framebuffer that the
        // window presents.
        virtual render_target swapchain_target() = 0;

        // Notify the device that the window backbuffer was resized —
        // the renderer's window_resized listener is the caller, with
        // the drawable's pixel size, and renderer::init makes the same
        // call once. The swapchain target's recorded extent updates so
        // the next pass viewport defaults match the window. A zero
        // extent means the window is minimised: the device stops
        // presenting (see @ref swapchain_suspended) until a later
        // non-zero resize, or its own surface poll, gives it a size to
        // rebuild against.
        virtual void resize_swapchain(uint32_t width, uint32_t height) = 0;

        // True while the backend has no presentable swapchain: the
        // surface reports no extent, or the last rebuild failed and is
        // retried at the next frame top. The main loop skips whole
        // frames while window::is_minimized(), so this is the device's
        // own state for what still reaches it — a surface that lags the
        // window, an out-of-date recovery that found no extent, a
        // failed rebuild. While set, a frame that does run executes its
        // off-screen passes but every pass that targets the swapchain
        // records nothing.
        virtual bool swapchain_suspended() const = 0;

        // True when the swapchain's format gamma-encodes every store (an
        // sRGB format), so what is drawn into it must be linear. The
        // backend prefers a UNORM format and picks an sRGB one only on a
        // surface that offers nothing else; the tonemap pass then leaves
        // its gamma encode to the store. Can change when the swapchain
        // is rebuilt.
        virtual bool swapchain_encodes_srgb() const = 0;

        // -- Display output -----------------------------------------------

        // Ask for the swapchain to present in @p encoding. The device
        // rebuilds its swapchain at the top of the next frame that finds
        // the encoding it presents in differ from what
        // @ref resolve_display_encoding gives for this request and the
        // display's capabilities, so a display that lacks the encoding
        // keeps (or returns to) SDR. @ref display_encoding::sdr, the
        // default, is what every device starts with.
        void request_display_encoding(display_encoding encoding) noexcept
        {
            m_requested_display_encoding = encoding;
        }

        // The encoding last asked for with @ref request_display_encoding.
        display_encoding requested_display_encoding() const noexcept
        {
            return m_requested_display_encoding;
        }

        // The encoding the swapchain presents in now: what a frame's
        // final pass encodes for. Changes only at a frame top.
        virtual display_encoding active_display_encoding() const = 0;

        // What the display the device presents to offers: the encodings
        // the device can present in there, and, where the graphics API or
        // the window system reports them, whether the system's HDR mode
        // is on and the display's SDR white and peak luminance.
        virtual display_capabilities query_display_capabilities() const = 0;

        // What the window system reports about the display (the engine
        // forwards it at start-up and whenever it changes); a backend
        // whose graphics API reports less completes its capabilities
        // from it (@ref merge_display_state).
        void set_display_hdr_state(const display_hdr_state& state) noexcept
        {
            m_display_hdr_state = state;
        }

        // The HDR10 metadata the display is handed while the device
        // presents in @ref display_encoding::hdr10, from the next frame
        // on, where the graphics API carries it.
        void set_hdr_metadata(const hdr_metadata& metadata) noexcept
        {
            m_hdr_metadata = metadata;
            ++m_hdr_metadata_revision;
        }

        // Allocate an off-screen render target: zero or more colour
        // attachments and an optional depth attachment, as
        // @ref render_target_descriptor lays out. Every attachment the
        // descriptor does not import is allocated by the device as a
        // sampled, single-mip texture of the target's shape and
        // released together with the target; an imported texture is
        // attached at the level / layer named and left to its owner.
        // The attachments are exposed via @ref render_target_color_texture
        // and @ref render_target_depth_texture so the next pass in the
        // chain can sample them. Returns an invalid handle, with the
        // reason logged, when @ref validate_render_target_descriptor
        // rejects the descriptor or an imported texture does not fit.
        virtual render_target create_render_target(const render_target_descriptor& descriptor) = 0;

        // Release a previously created off-screen render target and
        // its owned attachments. No-op for the swapchain handle.
        virtual void destroy(render_target handle) = 0;

        // Texture handle of colour attachment @p index of @p handle
        // (the texture the attachment was allocated as, or the imported
        // one), or an invalid handle for the swapchain or an index past
        // the target's colour attachments. Used by post-process passes
        // to bind the previous pass's output as a sampled input.
        virtual texture render_target_color_texture(render_target handle, uint32_t index = 0) = 0;

        // Texture handle of the depth attachment of @p handle, or an
        // invalid handle for the swapchain or a target created without
        // depth. The depth texture is allocated as a sampled texture so
        // a later pass can read it — the shadow passes render scene
        // depth into depth-only @c depth32_float targets and the lit
        // materials sample it.
        virtual texture render_target_depth_texture(render_target handle) = 0;

        // -- Queries ------------------------------------------------------

        // Read @p count timestamps of @p set from @p first into
        // @p out_ticks (in @c device_limits::timestamp_period_ns units)
        // without waiting. Returns false, leaving @p out_ticks alone,
        // when any of them has not completed yet — a caller keeps the
        // previous frame's values and retries next frame — or when the
        // device has no timestamp support.
        virtual bool resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks) = 0;

        // -- Frame boundary -----------------------------------------------

        // Frames the backend may have in flight at once: how many
        // frames' command buffers can be executing or queued while the
        // renderer records the next: the count @ref init was given
        // (the engine passes @c rendering_engine::graphics_settings::frames_in_flight),
        // clamped to the backend's ring. Fixed for the device's lifetime.
        virtual uint32_t frames_in_flight() const noexcept = 0;

        // The slot, in [0, @ref frames_in_flight), the current frame
        // records into; it advances at @ref end_frame. A frame's slot
        // is only reused once that frame's GPU work has retired, so a
        // caller that keeps one copy of a per-frame resource per slot
        // never rewrites a copy the GPU may still read. Host-visible
        // buffers created with @c buffer_usage_hint::dynamic_data need
        // no such care: the backend keeps a copy per slot itself (see
        // @ref write_buffer).
        virtual uint32_t frame_slot() const noexcept = 0;

        // Open a frame. The renderer calls this once per rendered
        // frame, before it creates the frame's command encoder and
        // before any per-frame host write (UBO uploads, bind-group
        // rebuilds, buffer re-uploads) for that frame. The device blocks
        // here until the GPU work of the frame that last used this
        // frame's slot has finished (the previous frame at one frame in
        // flight) and then frees the resources whose destruction it
        // deferred while that work could still reference them — so host
        // writes never race a device read and nothing is freed out from
        // under a command buffer that is being recorded.
        virtual void begin_frame() = 0;

        // Close the frame opened by @ref begin_frame, after the frame's
        // encoders have been submitted. The device presents the swapchain
        // image it acquired for this frame here and rolls its per-frame
        // bookkeeping. Work submitted outside a begin_frame / end_frame
        // bracket (start-up uploads, the IBL prefilter) needs no
        // bracket: the backend queues it and the next begin_frame
        // waits for it like a frame, so resources it referenced may be
        // destroyed right after the submit.
        virtual void end_frame() = 0;

        // Present the swapchain image the frame drew so far and give the
        // rest of the frame a fresh one: the frame's swapchain passes after
        // this call draw into the next image, which @ref end_frame
        // presents (frame generation shows a generated image before the
        // rendered one this way). Call it inside the frame, after
        // submitting the encoders that drew the image, at most once a
        // frame. The final present waits until half the measured interval
        // between such presents has passed since this one, out of the time
        // @ref begin_frame would otherwise spend waiting for the GPU
        // (frame_pacing.hpp). Returns whether the image was presented:
        // false without @ref device_features::intermediate_present, for a
        // frame that drew nothing to the swapchain, a second call or a
        // suspended swapchain; the frame then presents once.
        virtual bool present_intermediate()
        {
            return false;
        }

        // -- Command recording --------------------------------------------

        // Allocate a new command encoder. Each encoder records one
        // or more render passes into a command buffer whose execution
        // is deferred until @ref submit.
        virtual std::unique_ptr<command_encoder> create_command_encoder() = 0;

        // Submit the encoder's recorded work for execution. After
        // this call the encoder is consumed. A frame may submit several
        // encoders; they execute in the order they were submitted, and
        // each may render into the swapchain image (the device waits
        // for the image before the first that does and presents after
        // the last). Every encoder leaves the resources it used in
        // their resting states (see gpu/resource_state.hpp), so an
        // encoder may also be recorded before one submitted ahead of it.
        virtual void submit(std::unique_ptr<command_encoder> encoder) = 0;

        // An encoder for the async compute queue: compute passes, copies
        // and fills only, never a render pass. It records into a command
        // buffer of that queue's family, and every barrier it records
        // keeps to the stages that queue runs.
        // Acceleration structures (gpu/acceleration_structure.hpp). A
        // structure is created with its storage sized for its descriptor
        // and built by a command encoder (@c build_bottom_level,
        // @c build_top_level). Without @c device_features::ray_query, or
        // for a descriptor @c validate refuses, the call logs why and
        // returns an invalid handle; the default implementation is that.
        virtual acceleration_structure
        create_acceleration_structure(const acceleration_structure_descriptor& descriptor);

        // The bytes a compacted copy of @p source takes, read back after
        // the frame that built it completed; 0 until then, or when
        // @p source was not created with
        // @c acceleration_structure_allow_compaction.
        virtual uint64_t acceleration_structure_compacted_size(acceleration_structure source);

        // A structure of the compacted size of @p source (0 above makes
        // none), with the same level and flags, for
        // @c command_encoder::compact_acceleration_structure to copy
        // @p source into.
        virtual acceleration_structure create_compacted_acceleration_structure(acceleration_structure source);

        virtual std::unique_ptr<command_encoder> create_async_compute_encoder();

        // Submit an encoder from @ref create_async_compute_encoder to the
        // async compute queue at once, inside the frame bracket. It runs
        // after every earlier frame's work, may overlap this frame's
        // graphics work, and signals the returned value (0 when nothing
        // was submitted) on the device's async timeline. A graphics
        // submission that reads what it wrote waits that value
        // (@ref wait_async); the frame's last submission waits it anyway,
        // so the frame's end covers its async work. Buffers both queues
        // use are shared between their queue families, so no ownership
        // transfer is needed.
        virtual uint64_t submit_async(std::unique_ptr<command_encoder> encoder);

        // Make the next @ref submit wait the async timeline for @p value
        // before any of its commands run.
        virtual void wait_async(uint64_t value);

        // -- Overlay ------------------------------------------------------

        // A new, not yet initialised renderer for a Dear ImGui overlay on
        // this device (see @ref overlay_renderer). Null by default and in
        // a build that does not link ImGui.
        virtual std::unique_ptr<overlay_renderer> create_overlay_renderer();

        // -- Rasterization rate maps ---------------------------------------

        // Where @p map puts the screen on this device (rasterization_rate.hpp):
        // the physical size of the target a pass drawing through it needs,
        // and the physical position of each screen pixel column's and
        // row's centre, written into @p layout. False, leaving @p layout
        // as it was, on a device without
        // @c device_features::rasterization_rate_map (the default) or for a
        // map that is not @c rasterization_rate_map_valid.
        virtual bool map_rasterization_rate(const rasterization_rate_map& map, rasterization_rate_layout& layout);

#if defined(ALPHAENGINE_TOOLS)
        // -- Shader hot reload (tools builds) ------------------------------

        // Swap @c spirv in behind each live module of @p updates, keeping
        // every handle, and rebuild every pipeline created from one of
        // them, so the draws and dispatches recorded afterwards run the
        // new code while the callers keep the handles they hold. All or
        // nothing: when a new stage fails to create or a dependent
        // pipeline fails to rebuild, the reason is logged, nothing
        // changes and false is returned. A module whose handle is no
        // longer live is skipped. Call between frames; the replaced
        // backend objects may still be referenced by frames in flight
        // and are released through the backend's deferred destroy. The
        // default (a device without hot reload) changes nothing and
        // returns false.
        virtual bool reload_shader_modules(const std::vector<shader_module_update>& updates);

        // Whether @p module still names a live shader module on this
        // device, so a registry of modules can drop the ones their owner
        // has destroyed. False by default.
        virtual bool shader_module_live(shader_module module);
#endif

    protected:
        // Filled by the backend in @c init; see @ref features /
        // @ref limits / @ref info.
        device_features m_features{};
        device_limits m_limits{};
        device_info m_info{};

        // The display output state the non-virtual setters above keep for
        // the backend, which reads it at its frame top. The revision
        // counts @ref set_hdr_metadata calls, so a backend applies new
        // metadata once.
        display_encoding m_requested_display_encoding{display_encoding::sdr};
        display_hdr_state m_display_hdr_state{};
        hdr_metadata m_hdr_metadata{};
        uint32_t m_hdr_metadata_revision{0};

    private:
        float m_texture_lod_bias{0.0f};
    };

    // Construct a concrete device for the requested backend. The
    // returned device is in a not-yet-initialised state — the caller
    // must invoke @c init() with the live window's surface.
    ALPHA_API std::unique_ptr<device> create_device(backend_type type, const device_options& options = {});

    // Whether @ref create_device can build a device of @p type in this
    // build: Vulkan always, Direct3D 12 on Windows, Metal on Apple
    // platforms.
    ALPHA_API bool backend_available(backend_type type) noexcept;

    /**
     * @brief Allocates a per-frame upload slice of @p size bytes on
     *        @p gpu and copies @p data into it.
     * @return The slice, or an invalid allocation when the ring is full.
     */
    ALPHA_API upload_allocation upload(device& gpu, const void* data, size_t size);
} // namespace rendering_engine::gpu
