// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pipeline.hpp
 * @brief Pipeline state object — bakes shader, vertex layout, and fixed-
 *        function state at create time.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    // Blending and channel mask of one colour attachment. The same
    // factors apply to the colour and alpha channels.
    struct blend_state
    {
        bool enabled{false};
        blend_factor src{blend_factor::one};
        blend_factor dst{blend_factor::zero};
        blend_op op{blend_op::add};

        // Channels the pipeline writes; the rest keep the attachment's
        // previous value. Applies whether or not blending is enabled.
        color_write_mask write_mask{color_write_all};
    };

    struct depth_state
    {
        bool test_enabled{true};
        bool write_enabled{true};
        compare_function compare{compare_function::less};
    };

    // Stencil test and update for one face orientation.
    struct stencil_face_state
    {
        // The test between the reference value (set per pass through
        // @c render_pass_encoder::set_stencil_reference) and the
        // stored stencil value, both masked by @c stencil_state::read_mask.
        compare_function compare{compare_function::always};
        // Applied when the stencil test fails.
        stencil_op fail_op{stencil_op::keep};
        // Applied when the stencil test passes but the depth test fails.
        stencil_op depth_fail_op{stencil_op::keep};
        // Applied when both tests pass.
        stencil_op pass_op{stencil_op::keep};
    };

    // Stencil state of a pipeline. Only meaningful on a target whose
    // depth attachment carries a stencil plane (@c depth24_stencil8 or
    // the window backbuffer's stencil bits); off by default. The
    // reference value is dynamic so one pipeline serves many masks.
    struct stencil_state
    {
        bool test_enabled{false};
        stencil_face_state front;
        stencil_face_state back;
        uint32_t read_mask{0xFFu};
        uint32_t write_mask{0xFFu};
    };

    // Rasteriser depth bias, the usual fix for shadow acne: every
    // fragment's depth is offset by @c constant times the smallest
    // resolvable depth step plus @c slope times the polygon's depth
    // slope, and the sum is clamped to @c clamp when it is non-zero.
    // Maps to the Vulkan rasterisation state's depth bias (@c clamp
    // needs the @c depthBiasClamp feature and is 0 without it).
    struct depth_bias_state
    {
        bool enabled{false};
        float constant{0.0f};
        float slope{0.0f};
        float clamp{0.0f};
    };

    struct rasterizer_state
    {
        cull_mode cull{cull_mode::back};
        front_face front{front_face::counter_clockwise};
        polygon_mode polygon{polygon_mode::fill};
    };

    // Push-constant bytes every device takes at least: Vulkan's required
    // minimum of maxPushConstantsSize.
    constexpr uint32_t min_push_constants_size = 128;

    // A block of push constants a pipeline declares: @c size bytes from
    // byte @c offset, visible to @c stages. Both must be multiples of 4
    // and the block must end within @c device_limits::max_push_constants_size.
    // @c render_pass_encoder::push_constants writes into it, naming the
    // same stages. Maps to a @c VkPushConstantRange of the pipeline
    // layout.
    struct push_constant_range
    {
        shader_stages stages{shader_stages_default};
        uint32_t offset{0};
        uint32_t size{0};
    };

    // The attachments of a render pass as a graphics pipeline sees
    // them: their formats and sample count, nothing about their extent,
    // images, mips, layers or load / store ops. A backend compiles one
    // native pipeline per set a pipeline draws into (on Vulkan, through
    // VkPipelineRenderingCreateInfo; D3D12 and Metal key their pipeline
    // states the same way), so every target with the same formats — each
    // shadow cascade, cube face and bloom mip, a resized target — shares
    // it. Build one with @ref of (an off-screen target) or
    // @ref backbuffer (the window's), so two equal sets compare equal.
    struct attachment_formats
    {
        // Colour attachment formats in location order; entries past
        // @c color_count are ignored. With @c swapchain set, the one
        // colour attachment is the window's backbuffer and @c color[0]
        // is ignored: its format is the device's choice.
        std::array<texture_format, max_color_attachments> color{};
        uint32_t color_count{0};

        // Whether the pass renders with a depth attachment
        // (@c render_pass_descriptor::use_depth on a target that has
        // one), and its format; with @c swapchain set the depth is the
        // backbuffer's and @c depth is ignored.
        bool has_depth{false};
        texture_format depth{texture_format::depth24};

        // Samples per pixel of every attachment.
        uint32_t sample_count{1};

        // The attachments are the window's backbuffer
        // (@c device::swapchain_target).
        bool swapchain{false};

        // The formats a pass over a target of @p descriptor renders
        // into, with its depth only when @p use_depth. An imported
        // attachment's own format is the caller's to fill in (the
        // descriptor's format is ignored for it).
        static attachment_formats of(const render_target_descriptor& descriptor, bool use_depth)
        {
            attachment_formats formats{};
            formats.color_count = static_cast<uint32_t>(
                descriptor.color.size() < max_color_attachments ? descriptor.color.size() : max_color_attachments);
            for (uint32_t i = 0; i < formats.color_count; ++i)
            {
                formats.color[i] = descriptor.color[i].format;
            }
            formats.has_depth = use_depth && descriptor.with_depth;
            formats.depth = formats.has_depth ? descriptor.depth.format : texture_format::depth24;
            formats.sample_count = descriptor.sample_count;
            return formats;
        }

        // A pass over the window's backbuffer, with its depth plane when
        // @p use_depth.
        static attachment_formats backbuffer(bool use_depth)
        {
            attachment_formats formats{};
            formats.color_count = 1;
            formats.has_depth = use_depth;
            formats.swapchain = true;
            return formats;
        }

        // A depth-only pass (a shadow map, a depth pre-pass) into
        // @p depth_format.
        static attachment_formats depth_only(texture_format depth_format, uint32_t sample_count = 1)
        {
            attachment_formats formats{};
            formats.has_depth = true;
            formats.depth = depth_format;
            formats.sample_count = sample_count;
            return formats;
        }

        // A pass over one colour attachment of @p color_format, with an
        // optional depth attachment of @p depth_format.
        static attachment_formats single_color(texture_format color_format,
                                               bool with_depth = false,
                                               texture_format depth_format = texture_format::depth24)
        {
            attachment_formats formats{};
            formats.color[0] = color_format;
            formats.color_count = 1;
            formats.has_depth = with_depth;
            formats.depth = with_depth ? depth_format : texture_format::depth24;
            return formats;
        }
    };

    // Equality over what a pipeline compiles against: the colour formats
    // up to the count (none for the backbuffer, whose format the device
    // picks), the depth format when there is one, the sample count and
    // whether the attachments are the backbuffer.
    constexpr bool same_attachment_formats(const attachment_formats& a, const attachment_formats& b)
    {
        if (a.color_count != b.color_count || a.has_depth != b.has_depth || a.sample_count != b.sample_count ||
            a.swapchain != b.swapchain)
        {
            return false;
        }
        if (!a.swapchain)
        {
            for (uint32_t i = 0; i < a.color_count && i < max_color_attachments; ++i)
            {
                if (a.color[i] != b.color[i])
                {
                    return false;
                }
            }
            if (a.has_depth && a.depth != b.depth)
            {
                return false;
            }
        }
        return true;
    }

    // Pipeline state object: every piece of GPU state that a
    // backend can bake at create time lives here. Bound to a
    // @c render_pass_encoder by handle; binding does not consult any
    // string table.
    struct pipeline_descriptor
    {
        shader_module vertex_shader{};
        shader_module fragment_shader{};
        shader_module geometry_shader{};

        // Optional tessellation pair. Both must be either set or
        // both empty. Pipelines that bind tessellation must also
        // set @c topology to @c primitive_topology::patches and
        // give @c patch_control_points a non-zero value.
        shader_module tessellation_control_shader{};
        shader_module tessellation_evaluation_shader{};

        // A mesh pipeline (@c device_features::mesh_shader): a mesh stage,
        // optionally behind a task stage, in place of the vertex stage and
        // the stages after it, drawn with
        // @c render_pass_encoder::draw_mesh_tasks. Such a pipeline sets no
        // @ref vertex_shader, @ref geometry_shader or tessellation stage
        // and no @ref vertex_buffers, and draws triangles.
        shader_module task_shader{};
        shader_module mesh_shader{};

        std::vector<vertex_buffer_layout> vertex_buffers;

        primitive_topology topology{primitive_topology::triangles};

        // Number of vertices per patch when @c topology is
        // @c patches. Maps to @c VkPipelineTessellationStateCreateInfo's
        // @c patchControlPoints. Ignored for non-patch topologies.
        uint32_t patch_control_points{0};

        // Blend state of every colour attachment the pipeline draws
        // into, unless @ref attachment_blend overrides one.
        blend_state blend;
        depth_state depth;
        rasterizer_state rasterizer;
        stencil_state stencil;
        depth_bias_state depth_bias;

        // Per-attachment overrides for a multiple-render-target pass:
        // entry @c i applies to colour attachment @c i, and attachments
        // past the vector's end fall back to @ref blend. Entries past
        // the target's attachment count are ignored. Differing entries
        // need @c device_features::independent_blend; a device without
        // it blends every attachment like attachment 0 (logged once).
        std::vector<blend_state> attachment_blend;

        // Samples per pixel the pipeline rasterises at. Must equal the
        // @c render_target_descriptor::sample_count of every target it
        // draws into; 1 for the single-sampled targets the engine uses.
        uint32_t sample_count{1};

        // The attachment formats the pipeline draws into, which the
        // device compiles it for when it is created, on the job pool
        // (@c device::set_pipeline_compile_jobs), ahead of its first
        // draw. Empty: the device's pre-warm list decides (see
        // @ref pipeline_prewarms_for). A pass whose formats neither
        // names still draws, but compiles the pipeline while it records,
        // which @c device::compile_stats counts.
        std::vector<attachment_formats> attachments;

        // Bind-group layouts referenced by this pipeline. The index
        // into this vector is the slot number passed to
        // @c render_pass_encoder::set_bind_group.
        std::vector<bind_group_layout> bind_group_layouts;

        // Push-constant blocks the pipeline's stages read. They are part
        // of the pipeline layout: on Vulkan a bind group bound under one
        // pipeline stays bound across a switch to another only when both
        // declare the same bind-group layouts up to that slot *and* the
        // same ranges, so pipelines a pass switches between under one
        // bound group should declare identical ranges, used or not.
        std::vector<push_constant_range> push_constant_ranges;
    };

    /** @brief The number of stages a graphics pipeline can have (@ref graphics_stages). */
    constexpr std::size_t graphics_stage_count = 7;

    /**
     * @brief @p descriptor's stages, in the order vertex, fragment,
     *        geometry, tessellation control, tessellation evaluation, task
     *        and mesh; a stage it does not set is an invalid handle.
     */
    inline std::array<shader_module, graphics_stage_count> graphics_stages(const pipeline_descriptor& descriptor)
    {
        return {descriptor.vertex_shader,
                descriptor.fragment_shader,
                descriptor.geometry_shader,
                descriptor.tessellation_control_shader,
                descriptor.tessellation_evaluation_shader,
                descriptor.task_shader,
                descriptor.mesh_shader};
    }

    /** @brief Whether @p descriptor is a mesh pipeline (it sets a mesh stage). */
    inline bool is_mesh_pipeline(const pipeline_descriptor& descriptor)
    {
        return descriptor.mesh_shader.valid();
    }

    /**
     * @brief Why @p descriptor is not a valid mesh pipeline, or empty when it
     *        is one or is no mesh pipeline: a task stage without a mesh
     *        stage, or a mesh stage beside a vertex, geometry or
     *        tessellation stage, vertex buffers or a topology other than
     *        triangles.
     */
    ALPHA_API std::string mesh_pipeline_problems(const pipeline_descriptor& descriptor);

    // Compute-pipeline descriptor. Returned as the same
    // @c pipeline handle as graphics pipelines but bound only
    // through @c compute_pass_encoder::set_pipeline.
    struct compute_pipeline_descriptor
    {
        shader_module compute_shader{};

        // Bind-group layouts referenced by this pipeline. The
        // index into this vector is the slot number passed to
        // @c compute_pass_encoder::set_bind_group.
        std::vector<bind_group_layout> bind_group_layouts;
    };

    // Whether a pipeline that names no attachment formats of its own is
    // compiled ahead for @p formats, an entry of the device's pre-warm
    // list (@c device::prewarm_attachment_formats): the sample counts
    // agree, and the pipeline has a fragment stage exactly when the
    // formats have a colour attachment, so a depth-only variant (a
    // depth pre-pass's) is compiled for the depth-only entries and a
    // shading variant for the colour ones.
    constexpr bool pipeline_prewarms_for(const pipeline_descriptor& descriptor, const attachment_formats& formats)
    {
        return descriptor.attachments.empty() && descriptor.sample_count == formats.sample_count &&
               descriptor.fragment_shader.valid() == (formats.color_count > 0);
    }

    // What a device has compiled of its graphics pipelines: the variants
    // compiled ahead of their first draw, from the pipelines' own
    // attachment formats or the pre-warm list, and those a pass compiled
    // while it recorded because nothing had named its formats, in total
    // and since @c begin_frame. The second is what warm-up leaves
    // behind; after it, and across a resize, it stays at zero.
    struct pipeline_compile_stats
    {
        uint64_t compiled_ahead{0};
        uint64_t compiled_while_recording{0};
        uint32_t compiled_while_recording_this_frame{0};
    };
} // namespace rendering_engine::gpu
