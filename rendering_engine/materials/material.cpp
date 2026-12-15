// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/material.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include <assets/color.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/resources/texture_formats.hpp>

namespace rendering_engine
{
    material::material(std::shared_ptr<material_template> tmpl, const material_params& params, uint64_t keywords)
        : m_template(std::move(tmpl)), m_params(params), m_keywords(keywords)
    {
        rebind_variant();
        m_template->register_instance(this);
        if (m_template->draws_by_index())
        {
            m_record_slot = m_template->allocate_record();
        }
    }

    material::material(const std::shared_ptr<material_template>& tmpl)
        : material(tmpl, tmpl->descriptor().default_params)
    {
        if (!m_template->declares_resources())
        {
            return;
        }
        const material_parameter_layout& layout = m_template->parameter_layout();
        if (layout.size > 0)
        {
            m_parameter_values = material_parameter_defaults(layout);
            gpu::buffer_descriptor descriptor{};
            descriptor.size = layout.size;
            descriptor.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            m_parameter_buffer = device().create_buffer(descriptor);
            device().write_buffer(m_parameter_buffer, m_parameter_values.data(), m_parameter_values.size(), 0);
        }
        m_texture_bindings.resize(m_template->texture_slots().size());
        rebuild_declared_bind_group();
    }

    void material::collect_texture_assets(std::vector<const texture_asset*>& out) const
    {
        for (const texture_binding& binding : m_texture_bindings)
        {
            if (binding.asset != nullptr)
            {
                out.push_back(binding.asset.get());
            }
        }
    }

    material::~material()
    {
        // Instances are released while the device is live (before
        // rendering_engine::renderer::quit tears it down); the template
        // they share outlives them through the shared handle.
        m_template->unregister_instance(this);
        if (m_template->draws_by_index())
        {
            m_template->release_record(m_record_slot);
        }
        release_per_material_bind_group();
        if (m_parameter_buffer.valid())
        {
            device().destroy(m_parameter_buffer);
            m_parameter_buffer = {};
        }
    }

    bool material::set_float(std::string_view name, float value)
    {
        return write_parameter(name, {material_parameter_type::float1}, &value, sizeof(value));
    }

    bool material::set_vector(std::string_view name, const core::math::vec2& value)
    {
        const std::array<float, 2> components = {value.x, value.y};
        return write_parameter(name, {material_parameter_type::float2}, components.data(), sizeof(components));
    }

    bool material::set_vector(std::string_view name, const core::math::vec3& value)
    {
        const std::array<float, 3> components = {value.x, value.y, value.z};
        return write_parameter(name, {material_parameter_type::float3}, components.data(), sizeof(components));
    }

    bool material::set_vector(std::string_view name, const core::math::vec4& value)
    {
        const std::array<float, 4> components = {value.x, value.y, value.z, value.w};
        return write_parameter(name, {material_parameter_type::float4}, components.data(), sizeof(components));
    }

    bool material::set_int(std::string_view name, int32_t value)
    {
        return write_parameter(name, {material_parameter_type::int1}, &value, sizeof(value));
    }

    bool material::set_uint(std::string_view name, uint32_t value)
    {
        return write_parameter(name, {material_parameter_type::uint1}, &value, sizeof(value));
    }

    bool material::set_color(std::string_view name, const assets::color& color)
    {
        const std::array<float, 4> components = {static_cast<float>(color.r) / 255.0f,
                                                 static_cast<float>(color.g) / 255.0f,
                                                 static_cast<float>(color.b) / 255.0f,
                                                 static_cast<float>(color.a) / 255.0f};
        const material_parameter_member* member = m_template->parameter_layout().find(name);
        const std::size_t size = member != nullptr && member->type == material_parameter_type::float3
                                     ? sizeof(float) * 3
                                     : sizeof(components);
        return write_parameter(
            name, {material_parameter_type::float3, material_parameter_type::float4}, components.data(), size);
    }

    std::optional<core::math::vec4> material::parameter(std::string_view name) const
    {
        const material_parameter_member* member = m_template->parameter_layout().find(name);
        if (member == nullptr)
        {
            return std::nullopt;
        }
        const std::byte* source = m_parameter_values.data() + member->offset;
        core::math::vec4 value{0.0f, 0.0f, 0.0f, 0.0f};
        switch (member->type)
        {
        case material_parameter_type::int1:
        {
            int32_t stored = 0;
            std::memcpy(&stored, source, sizeof(stored));
            value.x = static_cast<float>(stored);
            break;
        }
        case material_parameter_type::uint1:
        {
            uint32_t stored = 0;
            std::memcpy(&stored, source, sizeof(stored));
            value.x = static_cast<float>(stored);
            break;
        }
        default:
        {
            std::array<float, 4> components{};
            std::memcpy(components.data(), source, material_parameter_size(member->type));
            value = core::math::vec4{components[0], components[1], components[2], components[3]};
            break;
        }
        }
        return value;
    }

    bool material::set_texture(std::string_view name, gpu::texture texture)
    {
        texture_binding binding{};
        binding.texture = texture;
        return bind_texture_slot(texture_slot_index(name), std::move(binding));
    }

    bool material::set_texture(std::string_view name, std::shared_ptr<texture_asset> asset)
    {
        texture_binding binding{};
        if (asset != nullptr)
        {
            binding.texture = asset->texture;
            binding.generation = asset->generation;
        }
        binding.asset = std::move(asset);
        return bind_texture_slot(texture_slot_index(name), std::move(binding));
    }

    bool material::clear_texture(std::string_view name)
    {
        return bind_texture_slot(texture_slot_index(name), texture_binding{});
    }

    bool material::set_keyword(std::string_view name, bool enabled)
    {
        const std::optional<uint64_t> bit = m_template->keyword_mask(name);
        if (!bit.has_value())
        {
            return false;
        }
        set_keywords(enabled ? (m_keywords | *bit) : (m_keywords & ~*bit));
        return true;
    }

    bool material::has_keyword(std::string_view name) const
    {
        const std::optional<uint64_t> bit = m_template->keyword_mask(name);
        return bit.has_value() && (m_key.keywords & *bit) != 0;
    }

    bool material::refresh_texture_assets()
    {
        const bool stale =
            std::any_of(m_texture_bindings.begin(),
                        m_texture_bindings.end(),
                        [](const texture_binding& binding)
                        { return binding.asset != nullptr && binding.asset->generation != binding.generation; });
        if (!stale)
        {
            return false;
        }
        for (texture_binding& binding : m_texture_bindings)
        {
            if (binding.asset != nullptr)
            {
                binding.texture = binding.asset->texture;
                binding.generation = binding.asset->generation;
            }
        }
        rebuild_declared_bind_group();
        return true;
    }

    std::size_t material::texture_slot_index(std::string_view name) const
    {
        const std::vector<material_texture_slot>& slots = m_template->texture_slots();
        const auto found = std::find_if(
            slots.begin(), slots.end(), [name](const material_texture_slot& slot) { return slot.name == name; });
        return static_cast<std::size_t>(found - slots.begin());
    }

    bool material::write_parameter(std::string_view name,
                                   std::initializer_list<material_parameter_type> types,
                                   const void* value,
                                   std::size_t size)
    {
        const material_parameter_member* member = m_template->parameter_layout().find(name);
        if (member == nullptr || std::find(types.begin(), types.end(), member->type) == types.end() ||
            size > material_parameter_size(member->type))
        {
            return false;
        }
        std::memcpy(m_parameter_values.data() + member->offset, value, size);
        device().write_buffer(m_parameter_buffer, m_parameter_values.data(), m_parameter_values.size(), 0);
        write_declared_record();
        return true;
    }

    bool material::bind_texture_slot(std::size_t index, texture_binding binding)
    {
        if (index >= m_texture_bindings.size())
        {
            return false;
        }
        const uint64_t keyword = m_template->texture_keyword_mask(index);
        const bool bound = binding.texture.valid();
        m_texture_bindings[index] = std::move(binding);
        rebuild_declared_bind_group();
        if (keyword != 0)
        {
            set_keywords(bound ? (m_keywords | keyword) : (m_keywords & ~keyword));
        }
        return true;
    }

    void material::rebuild_declared_bind_group()
    {
        release_per_material_bind_group();

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_template->per_material_layout();
        if (m_parameter_buffer.valid())
        {
            gpu::binding_value parameters{};
            parameters.binding = gpu::shader_bindings::material_params;
            parameters.kind = gpu::binding_kind::uniform_buffer;
            parameters.buffer_value = m_parameter_buffer;
            descriptor.entries.push_back(parameters);
        }
        for (std::size_t i = 0; i < m_texture_bindings.size(); ++i)
        {
            // An empty slot binds the invalid handle, which the device
            // fills with its placeholder texture.
            gpu::binding_value slot{};
            slot.binding = material_texture_binding(static_cast<uint32_t>(i));
            slot.kind = gpu::binding_kind::texture;
            slot.texture_value = m_texture_bindings[i].texture;
            descriptor.entries.push_back(slot);
        }
        m_per_material_bind_group = device().create_bind_group(descriptor);
        write_declared_record();
    }

    void material::write_declared_record()
    {
        if (!m_template->draws_by_index() || !m_template->declares_resources())
        {
            return;
        }
        // The parameter block, then a texture and a sampler index per slot
        // (material_record_size); an empty slot names the device's
        // placeholder of its dimension, as the bind group binds it.
        const material_parameter_layout& layout = m_template->parameter_layout();
        m_record_bytes.assign(m_template->descriptor().material_record_size, std::byte{0});
        std::copy(m_parameter_values.begin(), m_parameter_values.end(), m_record_bytes.begin());
        auto& gpu = device();
        const std::vector<material_texture_slot>& slots = m_template->texture_slots();
        for (std::size_t i = 0; i < m_texture_bindings.size(); ++i)
        {
            const gpu::texture bound = m_texture_bindings[i].texture;
            const gpu::texture texture = bound.valid() ? bound : gpu.placeholder_texture(slots[i].dimension);
            const std::array<uint32_t, 2> indices = {gpu.texture_bindless_index(texture),
                                                     gpu.texture_sampler_bindless_index(texture)};
            std::memcpy(m_record_bytes.data() + layout.size + i * sizeof(indices), indices.data(), sizeof(indices));
        }
        write_record(m_record_bytes);
    }

    material::carried_declarations material::release_declarations()
    {
        carried_declarations carried;
        carried.layout = m_template->parameter_layout();
        carried.values = std::move(m_parameter_values);
        carried.textures = m_template->texture_slots();
        carried.bindings = std::move(m_texture_bindings);
        carried.keywords = m_template->descriptor().keywords;
        for (std::size_t i = 0; i < carried.textures.size(); ++i)
        {
            carried.texture_keywords |= m_template->texture_keyword_mask(i);
        }
        carried.keyword_set = m_keywords;
        m_parameter_values.clear();
        m_texture_bindings.clear();
        if (m_template->draws_by_index())
        {
            m_template->release_record(m_record_slot);
        }
        m_record_slot = 0;
        release_per_material_bind_group();
        if (m_parameter_buffer.valid())
        {
            device().destroy(m_parameter_buffer);
            m_parameter_buffer = {};
        }
        // The template releases the pipelines these name.
        m_pipeline = {};
        m_pipeline_due = false;
        m_mirrored_pipeline = {};
        m_depth_prepass_pipelines = {};
        m_surface_prepass_pipelines = {};
        m_surface_capture_pipeline = {};
        m_depth_prepassed_pipelines = {};
        m_edge_pipelines = {};
        m_mesh_pipelines = {};
        return carried;
    }

    void material::adopt_declarations(carried_declarations carried)
    {
        const material_parameter_layout& layout = m_template->parameter_layout();
        if (layout.size > 0)
        {
            m_parameter_values = carry_material_parameters(carried.layout, carried.values, layout);
            gpu::buffer_descriptor descriptor{};
            descriptor.size = layout.size;
            descriptor.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            m_parameter_buffer = device().create_buffer(descriptor);
            device().write_buffer(m_parameter_buffer, m_parameter_values.data(), m_parameter_values.size(), 0);
        }
        uint64_t keywords = carry_template_keywords(
            carried.keyword_set, carried.keywords, carried.texture_keywords, m_template->descriptor().keywords);
        const std::vector<material_texture_slot>& slots = m_template->texture_slots();
        const std::vector<std::size_t> sources = carry_material_textures(carried.textures, slots);
        m_texture_bindings.assign(slots.size(), texture_binding{});
        for (std::size_t i = 0; i < slots.size(); ++i)
        {
            if (sources[i] < carried.bindings.size())
            {
                m_texture_bindings[i] = std::move(carried.bindings[sources[i]]);
                if (m_texture_bindings[i].texture.valid())
                {
                    keywords |= m_template->texture_keyword_mask(i);
                }
            }
        }
        if (m_template->draws_by_index())
        {
            m_record_slot = m_template->allocate_record();
        }
        m_keywords = keywords;
        if (m_template->declares_resources())
        {
            rebuild_declared_bind_group();
        }
        rebind_variant();
    }

    material_template& material::get_template() const
    {
        return *m_template;
    }

    const std::shared_ptr<material_template>& material::get_template_handle() const
    {
        return m_template;
    }

    gpu::pipeline material::pipeline() const
    {
        if (m_pipeline_due)
        {
            m_pipeline_due = false;
            m_pipeline = m_template->pipeline(m_key);
        }
        return m_pipeline;
    }

    gpu::pipeline material::edge_twin(std::size_t kind, bool mirrored, const pipeline_variant_key& key)
    {
        gpu::pipeline& twin = m_edge_pipelines[kind * 2 + (mirrored ? 1 : 0)];
        if (!twin.valid())
        {
            twin = m_template->pipeline(edges_variant(key));
        }
        return twin;
    }

    gpu::pipeline material::pipeline(bool mirrored, bool edges)
    {
        if (edges && m_params.wireframe)
        {
            return edge_twin(0, mirrored, facing_key(mirrored));
        }
        if (!mirrored)
        {
            return pipeline();
        }
        if (!m_mirrored_pipeline.valid())
        {
            m_mirrored_pipeline = m_template->pipeline(facing_key(true));
        }
        return m_mirrored_pipeline;
    }

    bool material::draws_in_depth_prepass() const
    {
        // The queue test is the scene pass's own (transparent picks the
        // transparent queue), and a transparent key never writes depth
        // anyway. A variant that skips the test or the write must not be
        // pre-passed either: depth it never writes in the scene pass
        // would otherwise start occluding other surfaces. An alpha-tested
        // variant discards in its fragment stage, which the depth-only
        // twin does not have, so it lays down its own depth instead. A
        // variant that reads the scene colour draws after the opaque queue
        // has been copied, and depth laid down ahead of that copy would hide
        // what it refracts.
        return m_template->descriptor().depth_prepass && !m_params.transparent && m_key.depth_test &&
               m_key.depth_write && !is_alpha_tested() && !reads_scene_color();
    }

    bool material::reads_scene_color() const
    {
        return m_template->descriptor().reads_scene_color ||
               (m_key.keywords & keyword_bit(material_keyword::use_transmission)) != 0;
    }

    bool material::draws_order_independent() const
    {
        return rendering_engine::draws_order_independent(m_key);
    }

    bool material::is_alpha_tested() const
    {
        return (m_key.keywords & keyword_bit(material_keyword::alpha_test)) != 0;
    }

    translucent_shadow_mode material::translucent_shadow() const
    {
        if (!m_params.transparent || is_alpha_tested() || !m_template->casts_translucent_shadows())
        {
            return translucent_shadow_mode::opaque;
        }
        return m_params.translucent_shadow;
    }

    gpu::pipeline material::depth_prepass_pipeline(bool mirrored, bool edges)
    {
        if (edges && m_params.wireframe)
        {
            return edge_twin(1, mirrored, depth_prepass_variant(facing_key(mirrored)));
        }
        gpu::pipeline& twin = m_depth_prepass_pipelines[mirrored ? 1 : 0];
        if (!twin.valid())
        {
            twin = m_template->pipeline(depth_prepass_variant(facing_key(mirrored)));
        }
        return twin;
    }

    gpu::pipeline material::surface_prepass_pipeline(bool mirrored, bool edges)
    {
        if (edges && m_params.wireframe)
        {
            return edge_twin(2, mirrored, surface_prepass_variant(facing_key(mirrored)));
        }
        gpu::pipeline& twin = m_surface_prepass_pipelines[mirrored ? 1 : 0];
        if (!twin.valid())
        {
            twin = m_template->pipeline(surface_prepass_variant(facing_key(mirrored)));
        }
        return twin;
    }

    gpu::pipeline material::surface_capture_pipeline()
    {
        if (!m_surface_capture_pipeline.valid() && m_template->descriptor().surface_capture && !m_params.transparent &&
            !is_skinned() && (m_key.keywords & keyword_bit(material_keyword::instanced)) == 0)
        {
            m_surface_capture_pipeline = m_template->pipeline(surface_capture_variant(facing_key(false)));
        }
        return m_surface_capture_pipeline;
    }

    gpu::pipeline material::depth_prepassed_pipeline(bool mirrored, bool edges)
    {
        if (edges && m_params.wireframe)
        {
            return edge_twin(3, mirrored, depth_prepassed_variant(facing_key(mirrored)));
        }
        gpu::pipeline& twin = m_depth_prepassed_pipelines[mirrored ? 1 : 0];
        if (!twin.valid())
        {
            twin = m_template->pipeline(depth_prepassed_variant(facing_key(mirrored)));
        }
        return twin;
    }

    bool material::draws_meshes() const
    {
        // The mesh stage reads the standard records alone, placed by the
        // draw's record.
        constexpr uint64_t unsupported =
            keyword_bit(material_keyword::skinned) | keyword_bit(material_keyword::instanced);
        return m_template->mesh_variants() && (m_key.keywords & unsupported) == 0;
    }

    gpu::pipeline material::mesh_pipeline(mesh_variant variant, bool mirrored)
    {
        if (!draws_meshes())
        {
            return {};
        }
        gpu::pipeline& found = m_mesh_pipelines[static_cast<std::size_t>(variant) * 2 + (mirrored ? 1 : 0)];
        if (!found.valid())
        {
            pipeline_variant_key key = facing_key(mirrored);
            if (variant == mesh_variant::depth_prepass)
            {
                key = depth_prepass_variant(key);
            }
            else if (variant == mesh_variant::depth_prepassed)
            {
                key = depth_prepassed_variant(key);
            }
            else if (variant == mesh_variant::surface_prepass)
            {
                key = surface_prepass_variant(key);
            }
            key.mesh = true;
            found = m_template->pipeline(key);
        }
        return found;
    }

    const pipeline_variant_key& material::variant_key() const
    {
        return m_key;
    }

    const material_params& material::params() const
    {
        return m_params;
    }

    uint64_t material::keywords() const
    {
        return m_keywords;
    }

    void material::set_params(const material_params& params)
    {
        m_params = params;
        rebind_variant();
        on_params_changed();
    }

    void material::set_transparent(bool transparent)
    {
        material_params params = m_params;
        params.transparent = transparent;
        set_params(params);
    }

    void material::set_opacity(float opacity)
    {
        material_params params = m_params;
        params.opacity = opacity;
        set_params(params);
    }

    void material::set_double_sided(bool double_sided)
    {
        material_params params = m_params;
        params.double_sided = double_sided;
        set_params(params);
    }

    void material::set_blending(blend_mode blending)
    {
        material_params params = m_params;
        params.blending = blending;
        set_params(params);
    }

    void material::set_wireframe(bool wireframe)
    {
        material_params params = m_params;
        params.wireframe = wireframe;
        set_params(params);
    }

    void material::set_depth_test(bool depth_test)
    {
        material_params params = m_params;
        params.depth_test = depth_test;
        set_params(params);
    }

    void material::set_depth_write(bool depth_write)
    {
        material_params params = m_params;
        params.depth_write = depth_write;
        set_params(params);
    }

    void material::set_order_independent(bool order_independent)
    {
        material_params params = m_params;
        params.order_independent = order_independent;
        set_params(params);
    }

    void material::set_translucent_shadow(translucent_shadow_mode mode)
    {
        material_params params = m_params;
        params.translucent_shadow = mode;
        set_params(params);
    }

    void material::set_fog(bool fog)
    {
        material_params params = m_params;
        params.fog = fog;
        set_params(params);
    }

    float material::reactive() const
    {
        return m_reactive;
    }

    void material::set_reactive(float reactive)
    {
        m_reactive = std::clamp(reactive, 0.0f, 1.0f);
    }

    gpu::bind_group_layout material::per_draw_layout() const
    {
        return m_template->per_draw_layout();
    }

    bool material::is_skinned() const
    {
        return m_template->skins(m_key.keywords);
    }

    uint32_t material::per_draw_slot() const
    {
        return m_template->per_draw_slot();
    }

    uint32_t material::per_material_slot() const
    {
        return m_template->per_material_slot();
    }

    gpu::bind_group material::per_material_bind_group() const
    {
        return m_per_material_bind_group;
    }

    gpu::bind_group material::draw_bind_group() const
    {
        return m_template->draws_by_index() ? m_template->record_group() : m_per_material_bind_group;
    }

    void material::bind_groups(gpu::render_pass_encoder& encoder) const
    {
        const gpu::bind_group group = draw_bind_group();
        if (!group.valid())
        {
            return;
        }
        encoder.set_bind_group(per_material_slot(), group);
        if (m_template->draws_by_index())
        {
            encoder.set_bind_group(gpu::bindless_group, device().bindless_bind_group());
        }
    }

    void material::write_record(std::span<const std::byte> bytes)
    {
        if (m_template->draws_by_index())
        {
            m_template->write_record(m_record_slot, bytes);
        }
    }

    assets::vertex_format material::required_vertex_format() const
    {
        return m_template->required_vertex_format(m_key.keywords);
    }

    uint32_t material::min_vertex_stride() const
    {
        return m_template->min_vertex_stride(m_key.keywords);
    }

    gpu::device& material::device() const
    {
        return m_template->device();
    }

    void material::set_keyword(material_keyword keyword, bool enabled)
    {
        const uint64_t bit = keyword_bit(keyword);
        set_keywords(enabled ? (m_keywords | bit) : (m_keywords & ~bit));
    }

    void material::set_keywords(uint64_t keywords)
    {
        if (keywords == m_keywords)
        {
            return;
        }
        m_keywords = keywords;
        rebind_variant();
    }

    void material::release_per_material_bind_group()
    {
        if (m_per_material_bind_group.valid())
        {
            device().destroy(m_per_material_bind_group);
            m_per_material_bind_group = {};
        }
    }

    gpu::texture
    material::upload_map(const assets::image& image, assets::color_space space, gpu::address_mode address) const
    {
        auto& gpu = device();

        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        descriptor.format = rgba8_format(space);
        descriptor.width = image.get_width();
        descriptor.height = image.get_height();
        descriptor.mipmaps = true;
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.address_u = address;
        descriptor.anisotropic = true;
        descriptor.address_v = address;
        descriptor.address_w = address;
        gpu::texture map = gpu.create_texture(descriptor);

        const size_t pixel_bytes =
            static_cast<size_t>(image.get_width()) * static_cast<size_t>(image.get_height()) * sizeof(assets::color);
        gpu.write_texture(map, image.get_pixels(), pixel_bytes);
        gpu.generate_mipmaps(map);
        return map;
    }

    void material::release_map(gpu::texture& map) const
    {
        if (!map.valid())
        {
            return;
        }
        device().destroy(map);
        map = {};
    }

    void material::rebind_variant()
    {
        // Order-independent transparency applies only where the template
        // and the device support it; elsewhere the surface keeps the sorted
        // transparent queue, its params unchanged.
        material_params params = m_params;
        params.order_independent = params.order_independent && m_template->order_independent();
        const pipeline_variant_key key = make_pipeline_variant_key(params, m_keywords);
        if (key == m_key && (m_pipeline.valid() || m_pipeline_due))
        {
            return;
        }
        m_key = key;
        m_pipeline = {};
        m_pipeline_due = true;
        // The clockwise and depth pre-pass twins belong to the old key;
        // the next draw that wants one resolves it again through the
        // cache.
        m_mirrored_pipeline = {};
        m_depth_prepass_pipelines = {};
        m_surface_prepass_pipelines = {};
        m_surface_capture_pipeline = {};
        m_depth_prepassed_pipelines = {};
        m_edge_pipelines = {};
        m_mesh_pipelines = {};
    }

    pipeline_variant_key material::facing_key(bool mirrored) const
    {
        pipeline_variant_key key = m_key;
        if (mirrored)
        {
            key.front = gpu::front_face::clockwise;
        }
        return key;
    }
} // namespace rendering_engine
