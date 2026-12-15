// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device_pipeline.cpp
 * @brief @c vk_device member functions that build graphics / compute
 *        pipelines and their layouts, and the tools-build shader hot
 *        reload that rebuilds them.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>
#include <rendering_engine/gpu/pipeline_limits.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        // True when every range of @p ranges is one Vulkan accepts on
        // @p device: a non-empty stage mask, a non-zero size, offset and
        // size in whole words, and an end within maxPushConstantsSize.
        // Logs the first bad range; the pipeline is then refused rather
        // than handed to vkCreatePipelineLayout, which would reject it.
        bool push_constant_ranges_valid(const vk_device& device, const std::vector<push_constant_range>& ranges)
        {
            for (const auto& range : ranges)
            {
                const uint64_t end = static_cast<uint64_t>(range.offset) + range.size;
                if (range.stages == 0u || range.size == 0u || range.offset % 4u != 0u || range.size % 4u != 0u ||
                    end > device.limits().max_push_constants_size)
                {
                    LOG_ERR("push-constant range (stages 0x%x, offset %u, size %u) is not valid on this device "
                            "(maxPushConstantsSize %u); the pipeline is not created",
                            range.stages,
                            range.offset,
                            range.size,
                            device.limits().max_push_constants_size);
                    return false;
                }
            }
            return true;
        }

        VkPipelineLayout build_pipeline_layout(VkDevice dev,
                                               vk_device& device,
                                               const std::vector<bind_group_layout>& layouts,
                                               const std::vector<push_constant_range>& ranges)
        {
            std::vector<VkDescriptorSetLayout> set_layouts;
            set_layouts.reserve(layouts.size());
            for (const auto& bgl : layouts)
            {
                if (auto* layout_record = device.lookup_bind_group_layout(bgl))
                {
                    set_layouts.push_back(layout_record->object);
                }
            }
            std::vector<VkPushConstantRange> push_ranges;
            push_ranges.reserve(ranges.size());
            for (const auto& range : ranges)
            {
                push_ranges.push_back({to_vk_stage_flags(range.stages), range.offset, range.size});
            }
            VkPipelineLayoutCreateInfo pli{};
            pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            pli.setLayoutCount = static_cast<uint32_t>(set_layouts.size());
            pli.pSetLayouts = set_layouts.data();
            pli.pushConstantRangeCount = static_cast<uint32_t>(push_ranges.size());
            pli.pPushConstantRanges = push_ranges.data();
            VkPipelineLayout layout = VK_NULL_HANDLE;
            const VkResult r = vkCreatePipelineLayout(dev, &pli, nullptr, &layout);
            if (r != VK_SUCCESS)
            {
                LOG_ERR("vkCreatePipelineLayout failed: %s (sets=%u, push-constant ranges=%u)",
                        vk_result_to_string(r),
                        static_cast<unsigned>(set_layouts.size()),
                        static_cast<unsigned>(push_ranges.size()));
            }
            return layout;
        }
    } // namespace

    namespace
    {
        VkStencilOpState to_vk_stencil_face(const stencil_face_state& face, const stencil_state& stencil)
        {
            VkStencilOpState state{};
            state.failOp = to_vk_stencil_op(face.fail_op);
            state.passOp = to_vk_stencil_op(face.pass_op);
            state.depthFailOp = to_vk_stencil_op(face.depth_fail_op);
            state.compareOp = to_vk_compare(face.compare);
            state.compareMask = stencil.read_mask;
            state.writeMask = stencil.write_mask;
            // Dynamic (VK_DYNAMIC_STATE_STENCIL_REFERENCE); the encoder
            // supplies it after each bind.
            state.reference = 0;
            return state;
        }

        VkPipelineColorBlendAttachmentState to_vk_blend_attachment(const blend_state& blend)
        {
            VkPipelineColorBlendAttachmentState cba{};
            cba.blendEnable = blend.enabled ? VK_TRUE : VK_FALSE;
            cba.srcColorBlendFactor = to_vk_blend_factor(blend.src);
            cba.dstColorBlendFactor = to_vk_blend_factor(blend.dst);
            cba.colorBlendOp = to_vk_blend_op(blend.op);
            cba.srcAlphaBlendFactor = to_vk_blend_factor(blend.src);
            cba.dstAlphaBlendFactor = to_vk_blend_factor(blend.dst);
            cba.alphaBlendOp = to_vk_blend_op(blend.op);
            cba.colorWriteMask = to_vk_color_write_mask(blend.write_mask);
            return cba;
        }

        bool same_blend(const blend_state& a, const blend_state& b)
        {
            return a.enabled == b.enabled && a.src == b.src && a.dst == b.dst && a.op == b.op &&
                   a.write_mask == b.write_mask;
        }

        // Build a graphics VkPipeline for dynamic rendering into
        // attachments of @p formats from @p inputs, the descriptor,
        // layout and shader modules resolved on the main thread. Reads no
        // device table, so a compile job runs it on any thread; the
        // pipeline cache is internally synchronised.
        VkPipeline build_graphics_pipeline(VkDevice dev,
                                           VkPipelineCache cache,
                                           const device_features& features,
                                           const vk_graphics_build_inputs& inputs,
                                           const vk_rendering_formats& formats)
        {
            const pipeline_descriptor& descriptor = inputs.descriptor;
            const VkPipelineLayout layout = inputs.layout;
            const uint32_t color_count = formats.color_count;
            const VkSampleCountFlagBits samples = formats.samples;
            // A stage whose feature the device did not grant cannot be
            // part of a pipeline (vkCreateGraphicsPipelines would be
            // rejected outright); the gap itself was logged once at
            // device creation.
            if (descriptor.geometry_shader.valid() && !features.geometry_shader)
            {
                LOG_ERR("vk_device: pipeline attaches a geometry shader but the device has no geometryShader "
                        "feature; refusing to build it");
                return VK_NULL_HANDLE;
            }
            if ((descriptor.tessellation_control_shader.valid() || descriptor.tessellation_evaluation_shader.valid()) &&
                !features.tessellation_shader)
            {
                LOG_ERR("vk_device: pipeline attaches tessellation shaders but the device has no "
                        "tessellationShader feature; refusing to build it");
                return VK_NULL_HANDLE;
            }
            const bool mesh = is_mesh_pipeline(descriptor);
            if (mesh && !features.mesh_shader)
            {
                LOG_ERR("vk_device: pipeline attaches a mesh shader but the device has no mesh shaders; refusing to "
                        "build it");
                return VK_NULL_HANDLE;
            }

            std::vector<VkPipelineShaderStageCreateInfo> stages;
            constexpr std::array<VkShaderStageFlagBits, graphics_stage_count> stage_bits{
                VK_SHADER_STAGE_VERTEX_BIT,
                VK_SHADER_STAGE_FRAGMENT_BIT,
                VK_SHADER_STAGE_GEOMETRY_BIT,
                VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
                VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
                VK_SHADER_STAGE_TASK_BIT_EXT,
                VK_SHADER_STAGE_MESH_BIT_EXT};
            for (size_t i = 0; i < stage_bits.size(); ++i)
            {
                if (inputs.modules[i] == VK_NULL_HANDLE)
                {
                    continue;
                }
                VkPipelineShaderStageCreateInfo si{};
                si.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                si.stage = stage_bits[i];
                si.module = inputs.modules[i];
                si.pName = "main";
                stages.push_back(si);
            }

            std::vector<VkVertexInputBindingDescription> vk_bindings;
            std::vector<VkVertexInputAttributeDescription> vk_attributes;
            for (uint32_t slot = 0; slot < descriptor.vertex_buffers.size(); ++slot)
            {
                const auto& vbl = descriptor.vertex_buffers[slot];
                VkVertexInputBindingDescription bd{};
                bd.binding = slot;
                bd.stride = vbl.stride;
                bd.inputRate = vbl.step_mode == vertex_step_mode::instance ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                                           : VK_VERTEX_INPUT_RATE_VERTEX;
                vk_bindings.push_back(bd);
                for (const auto& attr : vbl.attributes)
                {
                    VkVertexInputAttributeDescription ad{};
                    ad.binding = slot;
                    ad.location = attr.location;
                    ad.format = to_vk_vertex_format(attr.type, attr.components, attr.normalized);
                    ad.offset = attr.offset;
                    vk_attributes.push_back(ad);
                }
            }
            VkPipelineVertexInputStateCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vi.vertexBindingDescriptionCount = static_cast<uint32_t>(vk_bindings.size());
            vi.pVertexBindingDescriptions = vk_bindings.data();
            vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(vk_attributes.size());
            vi.pVertexAttributeDescriptions = vk_attributes.data();

            VkPipelineInputAssemblyStateCreateInfo ia{};
            ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            ia.topology = to_vk_topology(descriptor.topology);

            VkPipelineTessellationStateCreateInfo ts{};
            ts.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
            ts.patchControlPoints = descriptor.patch_control_points;
            const bool uses_tess =
                descriptor.topology == primitive_topology::patches && descriptor.patch_control_points > 0;

            VkPipelineViewportStateCreateInfo vp{};
            vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            vp.viewportCount = 1;
            vp.scissorCount = 1;

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = to_vk_polygon_mode(descriptor.rasterizer.polygon);
            if (rs.polygonMode != VK_POLYGON_MODE_FILL && !features.fill_mode_non_solid)
            {
                // Only FILL is legal without fillModeNonSolid: such a
                // device draws a wireframe's edges twin as a line list
                // (wireframe_edges.hpp) and fills its other variants,
                // and a point material's, rather than failing to build.
                rs.polygonMode = VK_POLYGON_MODE_FILL;
            }
            rs.cullMode = to_vk_cull_mode(descriptor.rasterizer.cull);
            // The winding is meant in the y-up NDC every target renders
            // through (gpu/coordinate_convention.hpp), which the encoder's
            // negative-height viewport keeps intact in framebuffer space.
            rs.frontFace = to_vk_front_face(descriptor.rasterizer.front);
            rs.lineWidth = 1.0f;
            // Depth bias in the rasteriser: the constant is in
            // resolvable depth steps, the slope scales the polygon's
            // depth gradient, and the clamp needs its own feature (0
            // means unclamped, which is what a device without it gets).
            rs.depthBiasEnable = descriptor.depth_bias.enabled ? VK_TRUE : VK_FALSE;
            rs.depthBiasConstantFactor = descriptor.depth_bias.constant;
            rs.depthBiasSlopeFactor = descriptor.depth_bias.slope;
            rs.depthBiasClamp = features.depth_bias_clamp ? descriptor.depth_bias.clamp : 0.0f;

            // The multisample state must match the pass's attachments; a
            // pipeline declared for another count draws at the pass's
            // count and says so.
            const VkSampleCountFlagBits declared = to_vk_sample_count(descriptor.sample_count);
            if (declared != samples)
            {
                LOG_WRN("vk_device: pipeline declares %u samples per pixel but the render pass has %u; "
                        "building it for the pass",
                        descriptor.sample_count,
                        static_cast<unsigned>(samples));
            }
            VkPipelineMultisampleStateCreateInfo ms{};
            ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            ms.rasterizationSamples = samples;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = descriptor.depth.test_enabled ? VK_TRUE : VK_FALSE;
            ds.depthWriteEnable = descriptor.depth.write_enabled ? VK_TRUE : VK_FALSE;
            ds.depthCompareOp = to_vk_compare(descriptor.depth.compare);
            ds.stencilTestEnable = descriptor.stencil.test_enabled ? VK_TRUE : VK_FALSE;
            ds.front = to_vk_stencil_face(descriptor.stencil.front, descriptor.stencil);
            ds.back = to_vk_stencil_face(descriptor.stencil.back, descriptor.stencil);

            // One blend state per colour attachment of the pass:
            // attachment i takes its override when the descriptor has
            // one, else the default. Differing entries need
            // independentBlend; without it every attachment blends
            // like attachment 0 (logged once).
            std::vector<VkPipelineColorBlendAttachmentState> cbas;
            cbas.reserve(color_count);
            bool independent = false;
            for (uint32_t i = 0; i < color_count; ++i)
            {
                const blend_state& blend =
                    i < descriptor.attachment_blend.size() ? descriptor.attachment_blend[i] : descriptor.blend;
                const blend_state& first =
                    !descriptor.attachment_blend.empty() ? descriptor.attachment_blend[0] : descriptor.blend;
                independent = independent || !same_blend(blend, first);
                cbas.push_back(to_vk_blend_attachment(blend));
            }
            if (independent && !features.independent_blend)
            {
                static std::atomic<bool> warned{false};
                if (!warned.exchange(true))
                {
                    LOG_WRN("vk_device: per-attachment blend states differ but the device has no independentBlend "
                            "feature; every attachment blends like attachment 0");
                }
                for (auto& cba : cbas)
                {
                    cba = cbas.front();
                }
            }
            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = static_cast<uint32_t>(cbas.size());
            cb.pAttachments = cbas.data();

            // Materials author their pipelines with @c stride==0 and
            // pass the real stride per draw via @c set_vertex_buffer, so
            // the stride is dynamic (core 1.3) and the encoder supplies
            // it through @c vkCmdBindVertexBuffers2. A pipeline that
            // reads no vertex buffer leaves the stride static: a dynamic
            // one would have to be set in the command buffer before its
            // first draw, which may come before any vertex buffer is
            // bound there. The stencil reference is dynamic on every
            // pipeline so one pipeline serves any mask value, and so is the
            // fragment shading rate where the device has variable-rate
            // shading, which every render pass sets as it begins
            // (render_pass_encoder::set_shading_rate).
            std::array<VkDynamicState, 5> dyn_states{
                VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_STENCIL_REFERENCE};
            uint32_t dyn_count = 3;
            if (features.variable_rate_shading)
            {
                dyn_states[dyn_count++] = VK_DYNAMIC_STATE_FRAGMENT_SHADING_RATE_KHR;
            }
            if (!vk_bindings.empty())
            {
                dyn_states[dyn_count++] = VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE;
            }
            VkPipelineDynamicStateCreateInfo dyn{};
            dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dyn.dynamicStateCount = dyn_count;
            dyn.pDynamicStates = dyn_states.data();

            // The attachments the pipeline renders into under dynamic
            // rendering: nothing but their formats and sample count.
            VkPipelineRenderingCreateInfo rendering{};
            rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
            rendering.colorAttachmentCount = color_count;
            rendering.pColorAttachmentFormats = formats.color.data();
            rendering.depthAttachmentFormat = formats.depth;
            rendering.stencilAttachmentFormat = formats.stencil;

            VkGraphicsPipelineCreateInfo gpi{};
            gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gpi.pNext = &rendering;
            gpi.stageCount = static_cast<uint32_t>(stages.size());
            gpi.pStages = stages.data();
            // A mesh pipeline has no vertex input or input assembly: its
            // mesh stage writes the primitives.
            gpi.pVertexInputState = mesh ? nullptr : &vi;
            gpi.pInputAssemblyState = mesh ? nullptr : &ia;
            gpi.pTessellationState = uses_tess ? &ts : nullptr;
            gpi.pViewportState = &vp;
            gpi.pRasterizationState = &rs;
            gpi.pMultisampleState = &ms;
            gpi.pDepthStencilState = &ds;
            gpi.pColorBlendState = &cb;
            gpi.pDynamicState = &dyn;
            gpi.layout = layout;
            gpi.renderPass = VK_NULL_HANDLE;
            // A pass that reads a shading rate image may draw with any
            // pipeline, which dynamic rendering then requires to say so.
            if (features.shading_rate_image)
            {
                gpi.flags |= VK_PIPELINE_CREATE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
            }

            VkPipeline result = VK_NULL_HANDLE;
            const VkResult r = vkCreateGraphicsPipelines(dev, cache, 1, &gpi, nullptr, &result);
            if (r != VK_SUCCESS)
            {
                LOG_ERR("vkCreateGraphicsPipelines failed: %s (stages=%u)",
                        vk_result_to_string(r),
                        static_cast<unsigned>(stages.size()));
            }
            return result;
        }
    } // namespace

    pipeline vk_device::create_pipeline(const pipeline_descriptor& descriptor)
    {
        vk_pipeline record{};
        record.descriptor = descriptor;

        if (!push_constant_ranges_valid(*this, descriptor.push_constant_ranges))
        {
            return {};
        }
        if (const std::string problems = mesh_pipeline_problems(descriptor); !problems.empty())
        {
            LOG_ERR("vk_device::create_pipeline: %s; the pipeline is not created", problems.c_str());
            return {};
        }
        if (is_mesh_pipeline(descriptor) && !features().mesh_shader)
        {
            LOG_ERR("vk_device::create_pipeline: the device has no mesh shaders; the mesh pipeline is not created");
            return {};
        }
        const std::array<shader_module, graphics_stage_count> stages = graphics_stages(descriptor);
        if (const std::string problems =
                binding_mismatches(descriptor.bind_group_layouts, stages, descriptor.push_constant_ranges);
            !problems.empty())
        {
            LOG_ERR("vk_device::create_pipeline: the shaders do not match the bind-group layouts or the device's "
                    "limits; the pipeline is "
                    "not created:\n%s",
                    problems.c_str());
            return {};
        }
        if (const vertex_input_selection input = vertex_input_of(descriptor); !input.problems.empty())
        {
            LOG_ERR("vk_device::create_pipeline: the vertex buffer layouts do not match the vertex shader; the "
                    "pipeline is not created:\n%s",
                    input.problems.c_str());
            return {};
        }
        record.layout = build_pipeline_layout(
            m_device.handle(), *this, descriptor.bind_group_layouts, descriptor.push_constant_ranges);
        if (record.layout == VK_NULL_HANDLE)
        {
            return {};
        }
        record.graphics_variants = std::make_shared<vk_graphics_variant_table>();
        record.build_inputs = make_build_inputs(record);

        pipeline h{};
        h.id = m_pipelines.insert(record);
        // Compile the variants the pipeline will draw with now, on the
        // job pool, for the formats it names or the pre-warm list.
        if (vk_pipeline* inserted = m_pipelines.lookup(h.id))
        {
            schedule_ahead_compiles(*inserted);
        }
        return h;
    }

    std::shared_ptr<const vk_graphics_build_inputs> vk_device::make_build_inputs(const vk_pipeline& record)
    {
        auto inputs = std::make_shared<vk_graphics_build_inputs>();
        inputs->descriptor = record.descriptor;
        // The vertex input state declares the attributes the vertex shader
        // reads, each buffer keeping the stride its draws bind; the record
        // keeps the layouts as given, so a reloaded shader is matched
        // against all of them.
        inputs->descriptor.vertex_buffers = vertex_input_of(record.descriptor).buffers;
        inputs->layout = record.layout;
        const std::array<shader_module, graphics_stage_count> modules = graphics_stages(record.descriptor);
        for (size_t i = 0; i < modules.size(); ++i)
        {
            if (!modules[i].valid())
            {
                continue;
            }
            if (const vk_shader_module* module = m_shader_modules.lookup(modules[i].id))
            {
                inputs->modules[i] = module->object;
            }
        }
        return inputs;
    }

    bool vk_device::resolve_rendering_formats(const attachment_formats& formats, vk_rendering_formats& out) const
    {
        out = {};
        out.samples = to_vk_sample_count(formats.sample_count);
        if (formats.swapchain)
        {
            out.color[0] = m_swapchain.surface_format();
            out.color_count = 1;
            if (formats.has_depth)
            {
                out.depth = m_physical_device.vk_format_for(m_swapchain.depth_format());
                const VkImageAspectFlags aspect = aspect_for_vk_format(out.depth);
                out.stencil = (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u ? out.depth : VK_FORMAT_UNDEFINED;
            }
            return out.color[0] != VK_FORMAT_UNDEFINED;
        }
        out.color_count = formats.color_count < max_color_attachments ? formats.color_count : max_color_attachments;
        for (uint32_t i = 0; i < out.color_count; ++i)
        {
            if (is_depth_texture_format(formats.color[i]))
            {
                return false;
            }
            out.color[i] = m_physical_device.vk_format_for(formats.color[i]);
        }
        if (formats.has_depth)
        {
            if (!is_depth_texture_format(formats.depth))
            {
                return false;
            }
            out.depth = m_physical_device.vk_format_for(formats.depth);
            const VkImageAspectFlags aspect = aspect_for_vk_format(out.depth);
            out.stencil = (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u ? out.depth : VK_FORMAT_UNDEFINED;
        }
        return out.color_count > 0 || formats.has_depth;
    }

    bool vk_device::compile_variant(vk_graphics_variant& variant, const vk_graphics_build_inputs& inputs)
    {
        // Whoever holds the lock compiles; whoever comes second finds the
        // variant ready and returns, so a pass that binds a variant a job
        // has not reached yet compiles it itself rather than wait for the
        // job pool, and the job then finds nothing to do.
        const std::lock_guard<std::mutex> lock(variant.build_mutex);
        if (variant.ready.load(std::memory_order_acquire))
        {
            return false;
        }
        const VkPipeline object =
            build_graphics_pipeline(m_device.handle(), m_pipeline_cache.handle(), m_features, inputs, variant.formats);
        if (object == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_device: vkCreateGraphicsPipelines failed for a pipeline variant (%u colour attachments)",
                    variant.formats.color_count);
        }
        variant.object.store(object, std::memory_order_relaxed);
        variant.ready.store(true, std::memory_order_release);
        return true;
    }

    void vk_device::schedule_compile(vk_pipeline& record, const attachment_formats& formats)
    {
        vk_rendering_formats resolved{};
        if (!resolve_rendering_formats(formats, resolved))
        {
            LOG_ERR("vk_device: attachment formats named for a pipeline are not renderable; nothing is compiled "
                    "ahead for them");
            return;
        }
        bool added = false;
        vk_graphics_variant* variant = record.graphics_variants->find_or_add(resolved, added);
        if (variant == nullptr)
        {
            LOG_ERR("vk_device: a pipeline has more than %u attachment-format variants; no more are compiled",
                    vk_graphics_variant_table::capacity);
            return;
        }
        if (!added)
        {
            return;
        }
        // The job owns what it reads: the variant table (the variant
        // lives in it) and the build inputs, so neither the pipeline's
        // destruction nor a hot reload pulls them from under it. Both
        // retire the variant first (cancel_compiles, finish_pending_
        // compiles), after which the job finds it ready and returns.
        auto job = [this, table = record.graphics_variants, inputs = record.build_inputs, variant]
        {
            static_cast<void>(table);
            if (compile_variant(*variant, *inputs))
            {
                m_compiled_ahead.fetch_add(1, std::memory_order_relaxed);
            }
        };
        if (m_compile_jobs != nullptr)
        {
            m_compile_jobs->dispatch(std::move(job));
        }
        else
        {
            job();
        }
    }

    void vk_device::schedule_ahead_compiles(vk_pipeline& record)
    {
        if (record.is_compute || record.graphics_variants == nullptr)
        {
            return;
        }
        if (!record.descriptor.attachments.empty())
        {
            for (const attachment_formats& formats : record.descriptor.attachments)
            {
                schedule_compile(record, formats);
            }
            return;
        }
        for (const attachment_formats& formats : m_prewarm_formats)
        {
            if (pipeline_prewarms_for(record.descriptor, formats))
            {
                schedule_compile(record, formats);
            }
        }
    }

    void vk_device::prewarm_attachment_formats(const attachment_formats& formats)
    {
        for (const attachment_formats& known : m_prewarm_formats)
        {
            if (same_attachment_formats(known, formats))
            {
                return;
            }
        }
        m_prewarm_formats.push_back(formats);
        m_pipelines.for_each(
            [&](vk_pipeline& record)
            {
                if (!record.is_compute && pipeline_prewarms_for(record.descriptor, formats))
                {
                    schedule_compile(record, formats);
                }
            });
    }

    void vk_device::set_pipeline_compile_jobs(core::job_pool* jobs)
    {
        if (jobs == m_compile_jobs)
        {
            return;
        }
        // The jobs handed to the previous pool may not have run; compile
        // what they would have, here, and let the pool run them out (each
        // then finds its variant ready), so that pool may go.
        finish_pending_compiles();
        if (m_compile_jobs != nullptr)
        {
            m_compile_jobs->wait_idle();
        }
        m_compile_jobs = jobs;
    }

    pipeline_compile_stats vk_device::compile_stats() const
    {
        pipeline_compile_stats stats{};
        stats.compiled_ahead = m_compiled_ahead.load(std::memory_order_relaxed);
        stats.compiled_while_recording = m_compiled_while_recording.load(std::memory_order_relaxed);
        stats.compiled_while_recording_this_frame = m_compiled_this_frame.load(std::memory_order_relaxed);
        return stats;
    }

    void vk_device::finish_pending_compiles()
    {
        m_pipelines.for_each(
            [&](vk_pipeline& record)
            {
                if (record.is_compute || record.graphics_variants == nullptr)
                {
                    return;
                }
                vk_graphics_variant_table& table = *record.graphics_variants;
                const uint32_t n = table.count.load(std::memory_order_acquire);
                for (uint32_t i = 0; i < n; ++i)
                {
                    if (compile_variant(*table.slots[i], *record.build_inputs))
                    {
                        m_compiled_ahead.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
    }

    std::vector<VkPipeline> vk_device::cancel_compiles(vk_pipeline& record)
    {
        std::vector<VkPipeline> objects;
        if (record.graphics_variants == nullptr)
        {
            return objects;
        }
        vk_graphics_variant_table& table = *record.graphics_variants;
        const uint32_t n = table.count.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i)
        {
            // Waits out a compile in progress; a job that has not started
            // finds the variant ready and returns without compiling.
            vk_graphics_variant& variant = *table.slots[i];
            const std::lock_guard<std::mutex> lock(variant.build_mutex);
            const VkPipeline object = variant.object.exchange(VK_NULL_HANDLE, std::memory_order_relaxed);
            if (object != VK_NULL_HANDLE)
            {
                objects.push_back(object);
            }
            variant.ready.store(true, std::memory_order_release);
        }
        return objects;
    }

    VkPipeline vk_device::graphics_pipeline_for(pipeline handle, const vk_rendering_formats& formats)
    {
        auto* record = m_pipelines.lookup(handle.id);
        if (record == nullptr || record->is_compute || record->graphics_variants == nullptr)
        {
            return VK_NULL_HANDLE;
        }
        // The secondaries of a parallel render pass bind from several
        // threads at once. A variant compiled ahead is read without a
        // lock; one still pending, or one nothing named, is compiled here
        // under that variant's own lock, which is what warm-up leaves to
        // the passes and what the counters report.
        vk_graphics_variant_table& table = *record->graphics_variants;
        vk_graphics_variant* variant = table.find(formats);
        if (variant != nullptr && variant->ready.load(std::memory_order_acquire))
        {
            return variant->object.load(std::memory_order_relaxed);
        }
        if (variant == nullptr)
        {
            bool added = false;
            variant = table.find_or_add(formats, added);
            if (variant == nullptr)
            {
                LOG_ERR("vk_device::graphics_pipeline_for: the pipeline has more than %u attachment-format variants",
                        vk_graphics_variant_table::capacity);
                return VK_NULL_HANDLE;
            }
        }
        if (compile_variant(*variant, *record->build_inputs))
        {
            m_compiled_while_recording.fetch_add(1, std::memory_order_relaxed);
            m_compiled_this_frame.fetch_add(1, std::memory_order_relaxed);
            LOG_DBG("vk_device: pipeline %llu compiled while recording for %u colour attachment(s)%s",
                    static_cast<unsigned long long>(handle.id),
                    formats.color_count,
                    formats.depth != VK_FORMAT_UNDEFINED ? " and depth" : "");
        }
        return variant->object.load(std::memory_order_relaxed);
    }

    pipeline vk_device::create_compute_pipeline(const compute_pipeline_descriptor& descriptor)
    {
        vk_pipeline record{};
        record.is_compute = true;
        if (const std::string problems = binding_mismatches(
                descriptor.bind_group_layouts, std::span<const shader_module>{&descriptor.compute_shader, 1}, {});
            !problems.empty())
        {
            LOG_ERR("vk_device::create_compute_pipeline: the shader does not match the bind-group layouts or the "
                    "device's limits; the pipeline "
                    "is not created:\n%s",
                    problems.c_str());
            return {};
        }
        record.compute_layouts = descriptor.bind_group_layouts;
        record.layout = build_pipeline_layout(m_device.handle(), *this, descriptor.bind_group_layouts, {});
        if (record.layout == VK_NULL_HANDLE)
        {
            return {};
        }

        auto* sm = m_shader_modules.lookup(descriptor.compute_shader.id);
        if (sm == nullptr || sm->object == VK_NULL_HANDLE)
        {
            LOG_ERR("vk_device::create_compute_pipeline: compute shader module is not live");
            vkDestroyPipelineLayout(m_device.handle(), record.layout, nullptr);
            return {};
        }

        record.compute_shader = descriptor.compute_shader;
        record.compute_object = build_compute_pipeline(sm->object, record.layout);
        if (record.compute_object == VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(m_device.handle(), record.layout, nullptr);
            return {};
        }

        pipeline h{};
        h.id = m_pipelines.insert(record);
        return h;
    }

    std::string vk_device::binding_mismatches(const std::vector<bind_group_layout>& layouts,
                                              std::span<const shader_module> modules,
                                              const std::vector<push_constant_range>& ranges) const
    {
        std::vector<const bind_group_layout_descriptor*> groups;
        groups.reserve(layouts.size());
        for (const bind_group_layout layout : layouts)
        {
            const vk_bind_group_layout* record = layout.valid() ? m_bind_group_layouts.lookup(layout.id) : nullptr;
            groups.push_back(record != nullptr ? &record->descriptor : nullptr);
        }
        std::string problems;
        for (const shader_module module : modules)
        {
            const vk_shader_module* record = module.valid() ? m_shader_modules.lookup(module.id) : nullptr;
            if (record == nullptr || !record->reflection.has_value())
            {
                continue;
            }
            const shader_stages bit = shader_stage_bit(record->stage);
            uint32_t push_constant_bytes = 0;
            for (const push_constant_range& range : ranges)
            {
                if ((range.stages & bit) != 0u)
                {
                    push_constant_bytes = std::max(push_constant_bytes, range.offset + range.size);
                }
            }
            const reflected_stage stage{record->stage, &*record->reflection};
            problems +=
                check_pipeline_bindings(std::span<const reflected_stage>{&stage, 1}, groups, push_constant_bytes);
            // And no more bindings of a kind than the device lets one stage reach.
            const stage_binding_counts counts = count_stage_bindings(record->stage, *record->reflection);
            problems +=
                check_pipeline_limits("the pipeline", std::span<const stage_binding_counts>{&counts, 1}, m_limits);
        }
        return problems;
    }

    vertex_input_selection vk_device::vertex_input_of(const pipeline_descriptor& descriptor) const
    {
        const vk_shader_module* record =
            descriptor.vertex_shader.valid() ? m_shader_modules.lookup(descriptor.vertex_shader.id) : nullptr;
        if (record == nullptr || !record->reflection.has_value())
        {
            vertex_input_selection all;
            all.buffers = descriptor.vertex_buffers;
            return all;
        }
        return select_vertex_input(descriptor.vertex_buffers, record->reflection->input_locations);
    }

    VkPipeline vk_device::build_compute_pipeline(VkShaderModule module, VkPipelineLayout layout)
    {
        VkPipelineShaderStageCreateInfo stage{};
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stage.module = module;
        stage.pName = "main";

        VkComputePipelineCreateInfo cpi{};
        cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpi.stage = stage;
        cpi.layout = layout;
        VkPipeline result = VK_NULL_HANDLE;
        if (!vk_check(vkCreateComputePipelines(m_device.handle(), m_pipeline_cache.handle(), 1, &cpi, nullptr, &result),
                      "vkCreateComputePipelines"))
        {
            return VK_NULL_HANDLE;
        }
        return result;
    }

    void vk_device::destroy(pipeline handle)
    {
        auto* record = m_pipelines.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        VkDevice dev = m_device.handle();
        std::vector<VkPipeline> graphics_objects = cancel_compiles(*record);
        VkPipeline compute_object = record->compute_object;
        VkPipelineLayout layout = record->layout;
        // The pipeline objects might still be bound by an in-flight
        // command buffer; defer the actual vkDestroy* until after
        // the next fence wait.
        enqueue_destroy(
            [dev, graphics_objects = std::move(graphics_objects), compute_object, layout]
            {
                for (VkPipeline p : graphics_objects)
                {
                    vkDestroyPipeline(dev, p, nullptr);
                }
                if (compute_object != VK_NULL_HANDLE)
                {
                    vkDestroyPipeline(dev, compute_object, nullptr);
                }
                if (layout != VK_NULL_HANDLE)
                {
                    vkDestroyPipelineLayout(dev, layout, nullptr);
                }
            });
        record->graphics_variants.reset();
        record->build_inputs.reset();
        record->compute_object = VK_NULL_HANDLE;
        record->layout = VK_NULL_HANDLE;
        m_pipelines.remove(handle.id);
    }

#if defined(ALPHAENGINE_TOOLS)
    // -- Shader hot reload -------------------------------------------------

    bool vk_device::shader_module_live(shader_module module)
    {
        return m_shader_modules.lookup(module.id) != nullptr;
    }

    bool vk_device::reload_shader_modules(const std::vector<shader_module_update>& updates)
    {
        if (!m_initialised || m_device.device_lost())
        {
            return false;
        }

        // 1. A new VkShaderModule for every live module of the batch
        //    (a module its owner destroyed meanwhile is skipped).
        struct staged_module
        {
            shader_module handle{};
            VkShaderModule object{VK_NULL_HANDLE};
            std::optional<shader_reflection> reflection;
            // The object and reflection the record held before the swap
            // below.
            VkShaderModule previous{VK_NULL_HANDLE};
            std::optional<shader_reflection> previous_reflection;
        };
        std::vector<staged_module> staged;
        const auto is_staged = [&staged](shader_module handle)
        {
            for (const staged_module& module : staged)
            {
                if (handle.valid() && module.handle == handle)
                {
                    return true;
                }
            }
            return false;
        };
        const auto discard_new_modules = [this, &staged]
        {
            for (const staged_module& module : staged)
            {
                vkDestroyShaderModule(m_device.handle(), module.object, nullptr);
            }
        };
        for (const shader_module_update& update : updates)
        {
            if (m_shader_modules.lookup(update.module.id) == nullptr || is_staged(update.module))
            {
                continue;
            }
            if (update.code.empty())
            {
                LOG_ERR("vk_device::reload_shader_modules: empty SPIR-V");
                discard_new_modules();
                return false;
            }
            VkShaderModuleCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            info.codeSize = update.code.size() * sizeof(uint32_t);
            info.pCode = update.code.data();
            VkShaderModule object = VK_NULL_HANDLE;
            if (!vk_check(vkCreateShaderModule(m_device.handle(), &info, nullptr, &object),
                          "vkCreateShaderModule (hot reload)"))
            {
                discard_new_modules();
                return false;
            }
            staged.push_back(staged_module{update.module, object, reflect_spirv(update.code), VK_NULL_HANDLE, {}});
        }
        if (staged.empty())
        {
            return true;
        }

        // 2. Swap the new objects in, so every pipeline build below
        //    resolves the replaced handles to the new code; undone if
        //    any build fails. Every variant compile still pending runs
        //    first, with the modules it was scheduled with, so the
        //    rebuild below sees every variant ready.
        finish_pending_compiles();
        for (staged_module& module : staged)
        {
            vk_shader_module* record = m_shader_modules.lookup(module.handle.id);
            module.previous = record->object;
            record->object = module.object;
            module.previous_reflection = std::move(record->reflection);
            record->reflection = module.reflection;
        }
        const auto uses_staged = [&is_staged](const pipeline_descriptor& descriptor)
        {
            const std::array<shader_module, graphics_stage_count> stages = graphics_stages(descriptor);
            return std::any_of(stages.begin(), stages.end(), is_staged);
        };

        // 3. Rebuild every pipeline built from a replaced module: the
        //    compute object, and each graphics variant for the
        //    attachment formats it was built for.
        struct rebuilt_graphics
        {
            vk_pipeline* record{nullptr};
            std::shared_ptr<const vk_graphics_build_inputs> inputs;
            std::vector<VkPipeline> objects;
        };
        struct rebuilt_compute
        {
            vk_pipeline* record{nullptr};
            VkPipeline object{VK_NULL_HANDLE};
        };
        std::vector<rebuilt_graphics> graphics;
        std::vector<rebuilt_compute> computes;
        bool failed = false;
        m_pipelines.for_each(
            [&](vk_pipeline& record)
            {
                if (failed)
                {
                    return;
                }
                if (record.is_compute)
                {
                    if (!is_staged(record.compute_shader))
                    {
                        return;
                    }
                    if (const std::string problems = binding_mismatches(
                            record.compute_layouts, std::span<const shader_module>{&record.compute_shader, 1}, {});
                        !problems.empty())
                    {
                        LOG_ERR("vk_device: a reloaded compute shader does not match its pipeline's layouts or the "
                                "device's limits:\n%s",
                                problems.c_str());
                        failed = true;
                        return;
                    }
                    const VkShaderModule module = m_shader_modules.lookup(record.compute_shader.id)->object;
                    const VkPipeline object = build_compute_pipeline(module, record.layout);
                    failed = object == VK_NULL_HANDLE;
                    if (!failed)
                    {
                        computes.push_back(rebuilt_compute{&record, object});
                    }
                    return;
                }
                if (!uses_staged(record.descriptor))
                {
                    return;
                }
                const std::array<shader_module, graphics_stage_count> stages = graphics_stages(record.descriptor);
                if (const std::string problems = binding_mismatches(
                        record.descriptor.bind_group_layouts, stages, record.descriptor.push_constant_ranges);
                    !problems.empty())
                {
                    LOG_ERR("vk_device: a reloaded shader does not match its pipeline's layouts or the device's "
                            "limits:\n%s",
                            problems.c_str());
                    failed = true;
                    return;
                }
                if (const vertex_input_selection input = vertex_input_of(record.descriptor); !input.problems.empty())
                {
                    LOG_ERR("vk_device: a reloaded vertex shader does not match its pipeline's vertex buffer "
                            "layouts:\n%s",
                            input.problems.c_str());
                    failed = true;
                    return;
                }
                rebuilt_graphics rebuilt{&record, make_build_inputs(record), {}};
                const vk_graphics_variant_table& table = *record.graphics_variants;
                const uint32_t variant_total = table.count.load(std::memory_order_acquire);
                for (uint32_t i = 0; i < variant_total; ++i)
                {
                    const VkPipeline object = build_graphics_pipeline(m_device.handle(),
                                                                      m_pipeline_cache.handle(),
                                                                      m_features,
                                                                      *rebuilt.inputs,
                                                                      table.slots[i]->formats);
                    if (object == VK_NULL_HANDLE)
                    {
                        failed = true;
                        break;
                    }
                    rebuilt.objects.push_back(object);
                }
                // Kept even after a failed build, so the objects that did
                // build are released below.
                graphics.push_back(std::move(rebuilt));
            });

        if (failed)
        {
            for (const rebuilt_graphics& rebuilt : graphics)
            {
                for (VkPipeline object : rebuilt.objects)
                {
                    vkDestroyPipeline(m_device.handle(), object, nullptr);
                }
            }
            for (const rebuilt_compute& rebuilt : computes)
            {
                vkDestroyPipeline(m_device.handle(), rebuilt.object, nullptr);
            }
            for (staged_module& module : staged)
            {
                vk_shader_module* record = m_shader_modules.lookup(module.handle.id);
                record->object = module.previous;
                record->reflection = std::move(module.previous_reflection);
            }
            discard_new_modules();
            LOG_WRN("vk_device: a pipeline failed to rebuild with the reloaded shaders; the previous ones stay");
            return false;
        }

        // 4. Commit: install the rebuilt objects and retire the old ones,
        //    and the old modules, behind every frame that may still use
        //    them.
        std::vector<VkShaderModule> retired_modules;
        std::vector<VkPipeline> retired_pipelines;
        for (const staged_module& module : staged)
        {
            if (module.previous != VK_NULL_HANDLE)
            {
                retired_modules.push_back(module.previous);
            }
        }
        size_t variant_count = 0;
        for (rebuilt_graphics& rebuilt : graphics)
        {
            // Outside any recording, so no bind reads the variants while
            // they change.
            vk_graphics_variant_table& table = *rebuilt.record->graphics_variants;
            for (size_t i = 0; i < rebuilt.objects.size(); ++i)
            {
                const VkPipeline previous = table.slots[i]->object.exchange(rebuilt.objects[i]);
                if (previous != VK_NULL_HANDLE)
                {
                    retired_pipelines.push_back(previous);
                }
                ++variant_count;
            }
            rebuilt.record->build_inputs = rebuilt.inputs;
        }
        for (const rebuilt_compute& rebuilt : computes)
        {
            if (rebuilt.record->compute_object != VK_NULL_HANDLE)
            {
                retired_pipelines.push_back(rebuilt.record->compute_object);
            }
            rebuilt.record->compute_object = rebuilt.object;
        }
        const VkDevice dev = m_device.handle();
        enqueue_destroy(
            [dev, retired_modules = std::move(retired_modules), retired_pipelines = std::move(retired_pipelines)]
            {
                for (VkPipeline object : retired_pipelines)
                {
                    vkDestroyPipeline(dev, object, nullptr);
                }
                for (VkShaderModule object : retired_modules)
                {
                    vkDestroyShaderModule(dev, object, nullptr);
                }
            });
        LOG_DBG("vk_device: hot reload replaced %zu shader module(s) used by %zu graphics pipeline(s) (%zu "
                "format variant(s) rebuilt; the rest build on first bind) and rebuilt %zu compute pipeline(s)",
                staged.size(),
                graphics.size(),
                variant_count,
                computes.size());
        return true;
    }
#endif
} // namespace rendering_engine::gpu::backend::vulkan
