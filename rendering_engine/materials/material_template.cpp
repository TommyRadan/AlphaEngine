// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/material_template.hpp>

#include <algorithm>
#include <cassert>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/view_resources.hpp>
#include <rendering_engine/wireframe_edges.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    uint32_t scalar_size(gpu::scalar_type type)
    {
        switch (type)
        {
        case gpu::scalar_type::float32:
        case gpu::scalar_type::int32:
        case gpu::scalar_type::uint32:
            return 4;
        case gpu::scalar_type::int16:
        case gpu::scalar_type::uint16:
            return 2;
        case gpu::scalar_type::int8:
        case gpu::scalar_type::uint8:
            return 1;
        }
        return 4;
    }

    // Byte extent of the furthest-reaching attribute in @p layout: the
    // narrowest vertex record the layout can be bound over without any
    // attribute fetch running past the end of the vertex.
    uint32_t layout_extent(const gpu::vertex_buffer_layout& layout)
    {
        uint32_t extent = 0;
        for (const auto& attribute : layout.attributes)
        {
            const uint32_t end = attribute.offset + attribute.components * scalar_size(attribute.type);
            extent = end > extent ? end : extent;
        }
        return extent;
    }
} // namespace

namespace rendering_engine
{
    std::optional<material_vertex_input> material_vertex_layout(assets::vertex_format format)
    {
        using assets::detail::vertex_channel;
        if (format == assets::vertex_format::custom || format == assets::vertex_format::position_uv_normal_tangent_skin)
        {
            return std::nullopt;
        }
        material_vertex_input input{};
        input.without_tangents = format;
        uint32_t offset = 0;
        uint32_t location = 0;
        for (const vertex_channel channel : assets::detail::vertex_format_channels(format))
        {
            uint32_t components = 0;
            switch (channel)
            {
            case vertex_channel::position:
            case vertex_channel::color:
            case vertex_channel::normal:
                components = 3;
                break;
            case vertex_channel::uv:
                components = 2;
                break;
            case vertex_channel::tangent:
                components = 4;
                input.tangent_location = location;
                input.without_tangents = assets::vertex_format::position_uv_normal;
                break;
            case vertex_channel::none:
            case vertex_channel::joints:
            case vertex_channel::weights:
                break;
            }
            if (components == 0)
            {
                break;
            }
            input.layout.attributes.push_back({location, components, gpu::scalar_type::float32, offset});
            offset += components * static_cast<uint32_t>(sizeof(float));
            ++location;
        }
        return input;
    }

    std::optional<std::string> validate_material_template(const material_template_descriptor& descriptor)
    {
        if (descriptor.name.empty())
        {
            return std::string{"it has no name"};
        }
        if (descriptor.vertex_shader.path.empty() || descriptor.fragment_shader.path.empty())
        {
            return std::string{"it names no vertex or no fragment shader"};
        }
        if (std::optional<std::string> error =
                validate_material_declarations(descriptor.parameters, descriptor.textures, descriptor.keywords))
        {
            return error;
        }
        if ((!descriptor.parameters.empty() || !descriptor.textures.empty()) &&
            !descriptor.material_layout.entries.empty())
        {
            return std::string{"it declares parameters or textures and a per-material layout of its own"};
        }
        for (const std::vector<std::string>& set : descriptor.prewarm)
        {
            for (const std::string& keyword : set)
            {
                const bool engine =
                    std::any_of(all_material_keywords.begin(),
                                all_material_keywords.end(),
                                [&keyword](material_keyword k) { return keyword == keyword_define(k); });
                const bool own = std::find(descriptor.keywords.begin(), descriptor.keywords.end(), keyword) !=
                                 descriptor.keywords.end();
                if (!engine && !own)
                {
                    return "its pre-warm list names the unknown keyword '" + keyword + "'";
                }
            }
        }
        return std::nullopt;
    }

    material_template::material_template(gpu::device& device, material_template_descriptor descriptor)
        : m_device(&device), m_descriptor(std::move(descriptor))
    {
        assert(!validate_material_template(m_descriptor).has_value() && "material_template: invalid descriptor");
        // The per-draw layout is always created, even when empty, so the
        // slot numbering (frame, draw, material) is the same for every
        // template and the passes need no special cases.
        m_per_draw_layout = m_device->create_bind_group_layout(m_descriptor.draw_layout);
        // What the device runs, asked once: the device outlives the template.
        const render_feature_plan plan = plan_render_features(*m_device);
        const bool mesh_clusters = plan.runs(render_feature::mesh_shader_clusters);
        m_bindless_materials = plan.runs(render_feature::bindless_materials);
        m_reduced_lit = !plan.runs(render_feature::full_lit_path);
        if (m_descriptor.mesh_stage && m_descriptor.frame_layout.valid() && mesh_clusters)
        {
            m_mesh_draw_layout = m_device->create_bind_group_layout(mesh_draw_layout_descriptor());
        }
        declare();
    }

    material_template::~material_template()
    {
        // Templates are released before the device tears its pools
        // down (the renderer's material library drops its materials, and
        // with them the templates they share, in material_library::quit),
        // so the device is live here.
        release_declarations();
        if (m_per_draw_layout.valid())
        {
            m_device->destroy(m_per_draw_layout);
            m_per_draw_layout = {};
        }
        if (m_mesh_draw_layout.valid())
        {
            m_device->destroy(m_mesh_draw_layout);
            m_mesh_draw_layout = {};
        }
    }

    bool material_template::mesh_variants() const
    {
        return m_mesh_draw_layout.valid();
    }

    void material_template::declare()
    {
        if (declares_resources())
        {
            // The declared resources make the per-material layout: the
            // parameter block, then one texture per slot, at the bindings
            // the generated declarations name.
            m_parameter_layout = layout_material_parameters(m_descriptor.parameters);
            if (!m_parameter_layout.members.empty())
            {
                m_descriptor.material_layout.entries.push_back(
                    {gpu::shader_bindings::material_params, gpu::binding_kind::uniform_buffer});
            }
            for (std::size_t i = 0; i < m_descriptor.textures.size(); ++i)
            {
                gpu::bind_group_layout_entry entry{};
                entry.binding = material_texture_binding(static_cast<uint32_t>(i));
                entry.kind = gpu::binding_kind::texture;
                entry.dimension = m_descriptor.textures[i].dimension;
                m_descriptor.material_layout.entries.push_back(entry);
                const std::string& keyword = m_descriptor.textures[i].keyword;
                m_texture_keyword_masks.push_back(keyword.empty() ? 0u : keyword_mask(keyword).value_or(0u));
            }
            m_declaration_defines =
                material_declaration_defines(m_parameter_layout, m_descriptor.textures, per_material_slot());
            // The declared resources make the record as well, so every such
            // template draws by index where it can (include/per_material.hlsli
            // reads either way).
            if (m_descriptor.material_record_size == 0)
            {
                m_descriptor.material_record_size =
                    material_record_size(m_parameter_layout, m_descriptor.textures.size());
            }
        }
        if (!m_descriptor.material_layout.entries.empty())
        {
            m_per_material_layout = m_device->create_bind_group_layout(m_descriptor.material_layout);
        }

        // Drawing by index needs the bindless tables, and the group
        // numbering the frame layout gives (frame, draw, records,
        // bindless), so the records land at the material slot and the
        // bindless group at its own.
        const bool by_index =
            m_descriptor.material_record_size != 0 && m_bindless_materials && m_descriptor.frame_layout.valid();
        if (by_index)
        {
            assert(per_material_slot() + 1 == gpu::bindless_group && "the record table sits below the bindless group");
            m_records = std::make_unique<material_records>(m_descriptor.material_record_size);
            gpu::bind_group_layout_descriptor record_layout{};
            gpu::bind_group_layout_entry records{gpu::shader_bindings::material_records,
                                                 gpu::binding_kind::storage_buffer};
            records.stages = gpu::shader_stages_vertex | gpu::shader_stages_fragment;
            record_layout.entries.push_back(records);
            m_record_layout = m_device->create_bind_group_layout(record_layout);
        }
    }

    void material_template::release_declarations()
    {
        // The device defers the destruction of what frames in flight may
        // still read.
        for (auto& [key, pipeline] : m_pipelines)
        {
            if (pipeline.valid())
            {
                m_device->destroy(pipeline);
            }
        }
        m_pipelines.clear();
        for (auto& [keywords, shaders] : m_shaders)
        {
            if (shaders.vertex.valid())
            {
                m_device->destroy(shaders.vertex);
            }
            if (shaders.fragment.valid())
            {
                m_device->destroy(shaders.fragment);
            }
            if (shaders.mesh.valid())
            {
                m_device->destroy(shaders.mesh);
            }
            if (shaders.surface.valid())
            {
                m_device->destroy(shaders.surface);
            }
            if (shaders.capture.valid())
            {
                m_device->destroy(shaders.capture);
            }
        }
        m_shaders.clear();
        if (m_record_group.valid())
        {
            m_device->destroy(m_record_group);
            m_record_group = {};
        }
        if (m_record_buffer.valid())
        {
            m_device->destroy(m_record_buffer);
            m_record_buffer = {};
        }
        if (m_record_layout.valid())
        {
            m_device->destroy(m_record_layout);
            m_record_layout = {};
        }
        if (m_per_material_layout.valid())
        {
            m_device->destroy(m_per_material_layout);
            m_per_material_layout = {};
        }
        m_records.reset();
        m_record_capacity = 0;
        m_parameter_layout = {};
        m_texture_keyword_masks.clear();
        m_declaration_defines.clear();
    }

    std::optional<std::string> material_template::redeclare(material_template_descriptor descriptor)
    {
        if (std::optional<std::string> invalid = validate_material_template(descriptor))
        {
            return invalid;
        }
        if (descriptor.name != m_descriptor.name)
        {
            return "it renames the template '" + m_descriptor.name + "' to '" + descriptor.name + "'";
        }
        // A built-in template builds its per-material group by hand, and its
        // instance type keeps resources of its own the carry knows nothing
        // of; a template of declared resources keeps them in the base.
        if (!descriptor.material_layout.entries.empty() || !declares_resources())
        {
            return std::string{"it is not a template whose instances hold declared resources alone"};
        }
        // Each instance gives up what the old declarations made it hold,
        // keeping its values, before they go, and takes the new ones once
        // they are made.
        std::vector<material::carried_declarations> carried;
        carried.reserve(m_instances.size());
        for (material* instance : m_instances)
        {
            carried.push_back(instance->release_declarations());
        }
        release_declarations();
        m_descriptor = std::move(descriptor);
        declare();
        for (std::size_t i = 0; i < m_instances.size(); ++i)
        {
            m_instances[i]->adopt_declarations(std::move(carried[i]));
        }
        return std::nullopt;
    }

    gpu::device& material_template::device() const
    {
        return *m_device;
    }

    const std::string& material_template::name() const
    {
        return m_descriptor.name;
    }

    const material_template_descriptor& material_template::descriptor() const
    {
        return m_descriptor;
    }

    gpu::pipeline material_template::pipeline(const pipeline_variant_key& key)
    {
        const uint64_t packed = key.pack();
        if (const auto found = m_pipelines.find(packed); found != m_pipelines.end())
        {
            return found->second;
        }

        if (key.mesh && !mesh_variants())
        {
            LOG_ERR("material_template %s: a mesh variant was asked for, but the template builds none",
                    m_descriptor.name.c_str());
            return {};
        }
        shaders_for(key.keywords);
        shader_set& shaders = m_shaders.at(key.keywords);
        if (key.mesh && !shaders.mesh.valid())
        {
            gpu::shader_variant mesh = m_descriptor.vertex_shader;
            mesh.defines = variant_defines(key.keywords, m_descriptor.vertex_shader.defines);
            mesh.defines.emplace_back("AE_MESH_SHADER", "");
            shaders.mesh = gpu::create_library_shader_module(*m_device, mesh, gpu::shader_stage::mesh);
        }

        gpu::pipeline_descriptor pipeline_descriptor{};
        if (key.mesh)
        {
            pipeline_descriptor.mesh_shader = shaders.mesh;
        }
        else
        {
            pipeline_descriptor.vertex_shader = shaders.vertex;
        }
        // A depth-only variant (the depth pre-pass's) draws into a target
        // with no colour attachment, so like the shadow passes it has no
        // fragment stage; its vertex stage is the very module the colour
        // variants of these keywords run.
        pipeline_descriptor.fragment_shader = key.depth_only ? gpu::shader_module{} : shaders.fragment;
        // The surface pre-pass twin of a template that writes the surface
        // target runs its fragment stage compiled for it; any other twin of
        // that pre-pass has none and leaves the target as it is.
        const bool writes_surface = key.depth_only && key.surface && m_descriptor.surface_prepass;
        if (writes_surface)
        {
            if (!shaders.surface.valid())
            {
                gpu::shader_variant surface = m_descriptor.fragment_shader;
                surface.defines = fragment_defines(key.keywords);
                surface.defines.emplace_back("AE_SURFACE_PREPASS", "");
                shaders.surface = gpu::create_library_shader_module(*m_device, surface, gpu::shader_stage::fragment);
            }
            pipeline_descriptor.fragment_shader = shaders.surface;
        }
        if (key.capture)
        {
            if (!m_descriptor.surface_capture)
            {
                return {};
            }
            if (!shaders.capture.valid())
            {
                gpu::shader_variant capture = m_descriptor.fragment_shader;
                capture.defines = fragment_defines(key.keywords);
                capture.defines.emplace_back("AE_SURFACE_CAPTURE", "");
                shaders.capture = gpu::create_library_shader_module(*m_device, capture, gpu::shader_stage::fragment);
            }
            pipeline_descriptor.fragment_shader = shaders.capture;
            pipeline_descriptor.attachments = {surface_capture_attachments()};
        }
        if (!key.mesh)
        {
            pipeline_descriptor.vertex_buffers = vertex_layouts_for(key.keywords);
        }
        pipeline_descriptor.topology = m_descriptor.topology;
        pipeline_descriptor.depth = to_depth_state(key);
        pipeline_descriptor.blend = to_blend_state(key.blending);
        if (key.depth_only && key.surface && !writes_surface)
        {
            pipeline_descriptor.blend.write_mask = 0;
        }
        if (draws_order_independent(key))
        {
            // The order-independent transparency pass's targets, over the
            // scene depth, both adding up what the surface writes; compiled
            // for them alone, ahead of the first draw.
            pipeline_descriptor.blend = order_independent_blend_state();
            pipeline_descriptor.attachments = {order_independent_attachments(view_scene_depth_format)};
        }
        pipeline_descriptor.rasterizer = to_rasterizer_state(key);
        // A device that rasterizes no polygon as lines draws a wireframe's
        // edges twin as a line list, over the edges the mesh draw builder
        // hands a draw (wireframe_edges.hpp); its other variants keep the
        // triangle list, which such a device fills.
        if (key.edges && key.polygon == gpu::polygon_mode::line && !key.mesh && !key.capture &&
            m_descriptor.topology == gpu::primitive_topology::triangles &&
            draws_wireframe_as_lines(m_device->features()))
        {
            pipeline_descriptor.topology = gpu::primitive_topology::lines;
            pipeline_descriptor.rasterizer.polygon = gpu::polygon_mode::fill;
        }
        if (m_descriptor.frame_layout.valid())
        {
            pipeline_descriptor.bind_group_layouts.push_back(m_descriptor.frame_layout);
        }
        pipeline_descriptor.bind_group_layouts.push_back(key.mesh ? m_mesh_draw_layout : m_per_draw_layout);
        if (draws_by_index())
        {
            pipeline_descriptor.bind_group_layouts.push_back(m_record_layout);
            pipeline_descriptor.bind_group_layouts.push_back(m_device->bindless_bind_group_layout());
        }
        else if (m_per_material_layout.valid())
        {
            pipeline_descriptor.bind_group_layouts.push_back(m_per_material_layout);
        }
        // Every variant of every template declares the draw index's
        // push-constant range, whether its shaders read it or not (the
        // instanced and ui ones do not): a pass binds its per-frame
        // group once and switches between these pipelines under it, which
        // Vulkan allows only across layouts with identical push-constant
        // ranges.
        // A mesh variant's stage reads it too (the batch it draws); it
        // binds every group again after a vertex variant, whose slot-1
        // layout differs anyway.
        gpu::push_constant_range push = per_draw_push_constant_range();
        if (key.mesh)
        {
            push.stages |= gpu::shader_stages_mesh;
        }
        pipeline_descriptor.push_constant_ranges.push_back(push);

        const gpu::pipeline built = m_device->create_pipeline(pipeline_descriptor);
        m_pipelines.emplace(packed, built);
        LOG_DBG("material_template %s: built pipeline variant %llx (%zu variants)",
                m_descriptor.name.c_str(),
                static_cast<unsigned long long>(packed),
                m_pipelines.size());
        return built;
    }

    bool material_template::has_variant(const pipeline_variant_key& key) const
    {
        return m_pipelines.find(key.pack()) != m_pipelines.end();
    }

    std::size_t material_template::variant_count() const
    {
        return m_pipelines.size();
    }

    std::size_t material_template::shader_set_count() const
    {
        return m_shaders.size();
    }

    gpu::bind_group_layout material_template::per_draw_layout() const
    {
        return m_per_draw_layout;
    }

    bool material_template::skins(uint64_t keywords) const
    {
        return (keywords & keyword_bit(material_keyword::skinned)) != 0 && !m_descriptor.skin_attributes.empty();
    }

    bool material_template::instances(uint64_t keywords) const
    {
        return (keywords & keyword_bit(material_keyword::instanced)) != 0 &&
               !m_descriptor.instance_layout.attributes.empty();
    }

    bool material_template::order_independent() const
    {
        return m_descriptor.order_independent;
    }

    gpu::bind_group_layout material_template::per_material_layout() const
    {
        return m_per_material_layout;
    }

    bool material_template::has_frame_layout() const
    {
        return m_descriptor.frame_layout.valid();
    }

    bool material_template::has_material_layout() const
    {
        return m_per_material_layout.valid();
    }

    uint32_t material_template::per_draw_slot() const
    {
        return has_frame_layout() ? 1u : 0u;
    }

    uint32_t material_template::per_material_slot() const
    {
        return per_draw_slot() + 1u;
    }

    assets::vertex_format material_template::required_vertex_format(uint64_t keywords) const
    {
        // A skinned record carries the tangent whether or not the variant
        // reads it, so the skin format stands for both.
        if (skins(keywords))
        {
            return m_descriptor.skinned_vertex_format;
        }
        return reads_tangents(keywords) ? m_descriptor.required_vertex_format
                                        : m_descriptor.vertex_format_without_tangents;
    }

    uint32_t material_template::min_vertex_stride(uint64_t keywords) const
    {
        const std::vector<gpu::vertex_buffer_layout> layouts = vertex_layouts_for(keywords);
        return layouts.empty() ? 0u : layout_extent(layouts.front());
    }

    const material_parameter_layout& material_template::parameter_layout() const
    {
        return m_parameter_layout;
    }

    const std::vector<material_texture_slot>& material_template::texture_slots() const
    {
        return m_descriptor.textures;
    }

    bool material_template::declares_resources() const
    {
        return !m_descriptor.parameters.empty() || !m_descriptor.textures.empty();
    }

    std::optional<uint64_t> material_template::keyword_mask(std::string_view name) const
    {
        for (const material_keyword keyword : all_material_keywords)
        {
            if (name == keyword_define(keyword))
            {
                return keyword_bit(keyword);
            }
        }
        for (std::size_t i = 0; i < m_descriptor.keywords.size(); ++i)
        {
            if (name == m_descriptor.keywords[i])
            {
                return template_keyword_bit(static_cast<uint32_t>(i));
            }
        }
        return std::nullopt;
    }

    uint64_t material_template::texture_keyword_mask(std::size_t index) const
    {
        return index < m_texture_keyword_masks.size() ? m_texture_keyword_masks[index] : 0u;
    }

    void material_template::prewarm()
    {
        (void)pipeline(make_pipeline_variant_key(m_descriptor.default_params, 0));
        for (const std::vector<std::string>& set : m_descriptor.prewarm)
        {
            uint64_t keywords = 0;
            for (const std::string& name : set)
            {
                keywords |= keyword_mask(name).value_or(0u);
            }
            (void)pipeline(make_pipeline_variant_key(m_descriptor.default_params, keywords));
        }
    }

    uint64_t material_template::shadow_caster_keywords(uint64_t keywords) noexcept
    {
        constexpr uint64_t dropped = keyword_bit(material_keyword::has_tangents) |
                                     keyword_bit(material_keyword::skinned) | keyword_bit(material_keyword::wireframe) |
                                     keyword_bit(material_keyword::no_fog);
        return keywords & ~dropped;
    }

    gpu::shader_variant material_template::shadow_caster_variant(uint64_t keywords,
                                                                 translucent_shadow_mode translucent) const
    {
        if (!has_shadow_caster())
        {
            return {};
        }
        gpu::shader_variant caster = m_descriptor.shadow_caster;
        caster.defines = translucent_shadow_defines(
            translucent, keyword_and_declaration_defines(shadow_caster_keywords(keywords), caster.defines));
        return caster;
    }

    gpu::shader_defines material_template::keyword_and_declaration_defines(uint64_t keywords,
                                                                           const gpu::shader_defines& base) const
    {
        gpu::shader_defines defines = keyword_defines(keywords, base);
        defines.insert(defines.end(), m_declaration_defines.begin(), m_declaration_defines.end());
        for (std::size_t i = 0; i < m_descriptor.keywords.size(); ++i)
        {
            if ((keywords & template_keyword_bit(static_cast<uint32_t>(i))) != 0)
            {
                defines.emplace_back(m_descriptor.keywords[i], "");
            }
        }
        return defines;
    }

    gpu::shader_defines material_template::variant_defines(uint64_t keywords, const gpu::shader_defines& base) const
    {
        gpu::shader_defines defines = keyword_and_declaration_defines(keywords, base);
        if (draws_by_index())
        {
            defines.emplace_back("AE_MATERIAL_BY_INDEX", "");
        }
        return defines;
    }

    gpu::shader_defines material_template::fragment_defines(uint64_t keywords) const
    {
        gpu::shader_defines defines = variant_defines(keywords, m_descriptor.fragment_shader.defines);
        // A template over the scene's per-frame group may shade with its
        // lights, which the reduced lit path binds fewer inputs of.
        if (m_reduced_lit && has_frame_layout())
        {
            defines.emplace_back("AE_REDUCED_LIT", "");
        }
        return defines;
    }

    uint32_t material_template::allocate_record()
    {
        assert(draws_by_index() && "only a template drawing by index keeps records");
        const uint32_t slot = m_records->allocate();
        if (slot > draw_data_flags::max_material_slot)
        {
            LOG_ERR("material_template %s: more than %u instances drawing by index",
                    m_descriptor.name.c_str(),
                    draw_data_flags::max_material_slot + 1);
        }
        if (m_records->slot_count() > m_record_capacity)
        {
            // Grow the buffer to twice what it held, upload every record
            // into it and point a new group at it. The device defers the
            // old buffer's and group's destruction past the frames that
            // may read them.
            uint32_t capacity = std::max(m_record_capacity, 64u);
            while (capacity < m_records->slot_count())
            {
                capacity *= 2;
            }
            gpu::buffer_descriptor buffer_descriptor{};
            buffer_descriptor.size = static_cast<std::size_t>(capacity) * m_records->stride();
            buffer_descriptor.usage = gpu::buffer_usage_storage;
            buffer_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            const gpu::buffer grown = m_device->create_buffer(buffer_descriptor);
            m_device->set_debug_name(grown, "material records");
            const std::span<const std::byte> bytes = m_records->bytes();
            m_device->write_buffer(grown, bytes.data(), bytes.size(), 0);

            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = m_record_layout;
            gpu::binding_value records{};
            records.binding = gpu::shader_bindings::material_records;
            records.kind = gpu::binding_kind::storage_buffer;
            records.buffer_value = grown;
            group_descriptor.entries.push_back(records);
            const gpu::bind_group group = m_device->create_bind_group(group_descriptor);

            if (m_record_group.valid())
            {
                m_device->destroy(m_record_group);
            }
            if (m_record_buffer.valid())
            {
                m_device->destroy(m_record_buffer);
            }
            m_record_buffer = grown;
            m_record_group = group;
            m_record_capacity = capacity;
        }
        else
        {
            // A reused slot was zeroed; the buffer still holds its last record.
            const std::span<const std::byte> record = m_records->record(slot);
            m_device->write_buffer(
                m_record_buffer, record.data(), record.size(), static_cast<std::size_t>(slot) * m_records->stride());
        }
        return slot;
    }

    void material_template::release_record(uint32_t slot)
    {
        if (m_records != nullptr)
        {
            m_records->release(slot);
        }
    }

    void material_template::write_record(uint32_t slot, std::span<const std::byte> bytes)
    {
        assert(draws_by_index() && "only a template drawing by index keeps records");
        if (m_records->write(slot, bytes))
        {
            const std::span<const std::byte> record = m_records->record(slot);
            m_device->write_buffer(
                m_record_buffer, record.data(), record.size(), static_cast<std::size_t>(slot) * m_records->stride());
        }
    }

    const std::vector<material*>& material_template::instances() const
    {
        return m_instances;
    }

    void material_template::register_instance(material* instance)
    {
        m_instances.push_back(instance);
    }

    void material_template::unregister_instance(material* instance)
    {
        m_instances.erase(std::remove(m_instances.begin(), m_instances.end(), instance), m_instances.end());
    }

    const material_template::shader_set& material_template::shaders_for(uint64_t keywords)
    {
        // Only the keyword bits reach the preprocessor, so two keys that
        // differ in fixed-function state alone share one compile.
        if (const auto found = m_shaders.find(keywords); found != m_shaders.end())
        {
            return found->second;
        }

        shader_set shaders{};

        // Created through the library helper so a tools build's hot
        // reload can swap an edited stage in behind these handles and
        // rebuild every variant built from them in place.
        gpu::shader_variant vertex = m_descriptor.vertex_shader;
        vertex.defines = variant_defines(keywords, m_descriptor.vertex_shader.defines);
        shaders.vertex = gpu::create_library_shader_module(*m_device, vertex, gpu::shader_stage::vertex);

        gpu::shader_variant fragment = m_descriptor.fragment_shader;
        fragment.defines = fragment_defines(keywords);
        shaders.fragment = gpu::create_library_shader_module(*m_device, fragment, gpu::shader_stage::fragment);

        return m_shaders.emplace(keywords, shaders).first->second;
    }

    std::vector<gpu::vertex_buffer_layout> material_template::vertex_layouts_for(uint64_t keywords) const
    {
        std::vector<gpu::vertex_buffer_layout> layouts = m_descriptor.vertex_layouts;
        if (layouts.empty())
        {
            return layouts;
        }
        auto& attributes = layouts.front().attributes;
        if (!reads_tangents(keywords) &&
            m_descriptor.tangent_location != material_template_descriptor::no_tangent_location)
        {
            // A tangent-less variant must not declare the tangent
            // attribute: the record it draws is narrower, and the
            // attribute would fetch past every vertex.
            attributes.erase(std::remove_if(attributes.begin(),
                                            attributes.end(),
                                            [this](const gpu::vertex_attribute& attribute)
                                            { return attribute.location == m_descriptor.tangent_location; }),
                             attributes.end());
        }
        if (skins(keywords))
        {
            // The joints and weights sit after the tangent in the skinned
            // record, which keeps them in place whether or not the tangent
            // attribute itself is read.
            attributes.insert(
                attributes.end(), m_descriptor.skin_attributes.begin(), m_descriptor.skin_attributes.end());
        }
        if (instances(keywords))
        {
            layouts.push_back(m_descriptor.instance_layout);
        }
        return layouts;
    }

    bool material_template::reads_tangents(uint64_t keywords) const
    {
        // A template without a tangent channel reads its full layout
        // regardless of the keyword; one with a channel reads it only
        // when the keyword asks for it.
        if (m_descriptor.tangent_location == material_template_descriptor::no_tangent_location)
        {
            return true;
        }
        return (keywords & keyword_bit(material_keyword::has_tangents)) != 0;
    }
} // namespace rendering_engine
