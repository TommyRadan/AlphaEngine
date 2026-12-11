// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/standard_material.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

#include <assets/vertex.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/materials/subsurface_profiles.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace
{
    // std140 layout for the per-material params UBO, twelve vec4 rows:
    //   0  baseColor   (rgb tint, a alpha)
    //   16 emissive    (rgb colour, a intensity)
    //   32 params      (x metalness, y roughness, z opacity, w occlusion strength)
    //   48 iblParams   (x ibl enabled, y ibl intensity, z alpha cutoff,
    //                   w dielectric F0 from the ior)
    //   64 specular    (rgb specular colour, linear; a specular factor)
    //   80 clearcoat   (x clear coat factor, y clear coat roughness)
    //   96 sheen       (rgb sheen colour, linear; a sheen roughness)
    //   112 anisotropy (x anisotropy strength, y and z the cosine and sine
    //                   of its rotation; w the number of the scattering
    //                   profile, subsurface_profiles.hpp)
    //   128 subsurface (rgb scattering colour; a scattering radius)
    //   144 transmission (x transmission factor, y thickness, z inverse
    //                   attenuation distance, 0 for none; w ior)
    //   160 attenuation (rgb attenuation colour, linear)
    //   176 diffuseTransmission (rgb diffuse transmission colour, linear;
    //                   a diffuse transmission factor)
    // 192 bytes total. Which maps are sampled is a compile-time keyword,
    // not a flag in here.
    constexpr size_t material_ubo_size = 192;
    constexpr size_t material_param_count = material_ubo_size / sizeof(float);

    // The record standard.hlsl reads when the template draws by index
    // (StandardRecord): the params block above, then a texture and a
    // sampler index of the bindless tables per map, in the order of
    // record_maps, padded to a multiple of 16.
    constexpr std::size_t record_map_count = 22;
    // The two cube maps among them, the environment's.
    constexpr std::size_t irradiance_map = 6;
    constexpr std::size_t prefiltered_map = 7;
    struct standard_record
    {
        std::array<float, material_param_count> params{};
        std::array<uint32_t, 44> maps{};
    };
    static_assert(sizeof(standard_record) == 368, "a standard record is twelve vec4s and eleven uvec4s");
    static_assert(2 * record_map_count <= std::tuple_size_v<decltype(standard_record::maps)>);

    // Attribute location of the tangent in the position+uv+normal+tangent
    // stream (see tangent_vertex_layout).
    constexpr uint32_t tangent_location = 3;

    // Attribute locations of the skinned record's joint indices and
    // weights, read by the SKINNED variant (standard.hlsl).
    constexpr uint32_t joints_location = 4;
    constexpr uint32_t weights_location = 5;

    // Attribute locations of the INSTANCED variant's per-instance stream
    // (rendering_engine::mesh_instance): the model matrix's four columns,
    // then the tint.
    constexpr uint32_t instance_model_location = 6;
    constexpr uint32_t instance_tint_location = 10;

    // Every keyword the map set can turn on; the tangent flag joins them.
    constexpr uint64_t keywords_default =
        rendering_engine::keyword_bit(rendering_engine::material_keyword::has_tangents);

    // Vertex-buffer layout matching the memory layout of
    // assets::vertex_position_uv_normal_tangent. Locations: 0 position,
    // 1 uv, 2 normal, 3 tangent.
    rendering_engine::gpu::vertex_buffer_layout tangent_vertex_layout()
    {
        namespace gpu = rendering_engine::gpu;
        using tangent_vertex = assets::vertex_position_uv_normal_tangent;
        gpu::vertex_buffer_layout layout{};
        layout.stride = sizeof(tangent_vertex);
        layout.attributes.push_back({0, 3, gpu::scalar_type::float32, offsetof(tangent_vertex, pos)});
        layout.attributes.push_back({1, 2, gpu::scalar_type::float32, offsetof(tangent_vertex, uv)});
        layout.attributes.push_back({2, 3, gpu::scalar_type::float32, offsetof(tangent_vertex, normal)});
        layout.attributes.push_back(
            {tangent_location, 4, gpu::scalar_type::float32, offsetof(tangent_vertex, tangent)});
        return layout;
    }

    // The index of refraction as set_ior holds it: 1 or more, 1.5 for a
    // value that is not finite.
    float held_ior(float ior)
    {
        return std::isfinite(ior) ? std::max(ior, 1.0f) : 1.5f;
    }

    // The specular factor as set_specular_factor holds it: 0 to 1, 1 for a
    // value that is not finite.
    float held_specular_factor(float factor)
    {
        return std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 1.0f;
    }

    // The specular colour as set_specular_color holds it: each component 0
    // or more, 1 for one that is not finite.
    core::math::vec3 held_specular_color(const core::math::vec3& color)
    {
        const auto component = [](float value) { return std::isfinite(value) ? std::max(value, 0.0f) : 1.0f; };
        return core::math::vec3{component(color.x), component(color.y), component(color.z)};
    }

    // A clear coat's factor or roughness as set_clearcoat_factor and
    // set_clearcoat_roughness hold it: 0 to 1, 0 for a value that is not
    // finite.
    float held_clearcoat_value(float value)
    {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    }

    // A sheen colour as set_sheen_color holds it: each component 0 to 1, 0
    // for one that is not finite.
    core::math::vec3 held_sheen_color(const core::math::vec3& color)
    {
        return core::math::vec3{
            held_clearcoat_value(color.x), held_clearcoat_value(color.y), held_clearcoat_value(color.z)};
    }

    // An anisotropy rotation as set_anisotropy_rotation holds it: any finite
    // angle, 0 for one that is not.
    float held_rotation(float radians)
    {
        return std::isfinite(radians) ? radians : 0.0f;
    }

    // A scattering radius as set_subsurface_radius holds it: at least 0, 0
    // for one that is not finite.
    float held_subsurface_radius(float radius)
    {
        return std::isfinite(radius) ? std::max(radius, 0.0f) : 0.0f;
    }

    // A volume's thickness as set_thickness holds it: 0 or more, 0 for a
    // value that is not finite.
    float held_thickness(float thickness)
    {
        return std::isfinite(thickness) ? std::max(thickness, 0.0f) : 0.0f;
    }

    // An attenuation distance as set_attenuation_distance holds it: above 0,
    // infinite (no attenuation) for 0 or less or a value that is not a
    // number.
    float held_attenuation_distance(float distance)
    {
        return distance > 0.0f ? distance : std::numeric_limits<float>::infinity();
    }

    // A colour each component of which is 0 to 1, 1 for one that is not
    // finite: an attenuation colour or a diffuse transmission colour, as
    // their setters hold them.
    core::math::vec3 held_unit_color(const core::math::vec3& color)
    {
        const auto component = [](float value) { return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f; };
        return core::math::vec3{component(color.x), component(color.y), component(color.z)};
    }
} // namespace

namespace rendering_engine
{
    material_template_descriptor standard_material::template_descriptor(gpu::bind_group_layout frame_layout)
    {
        material_template_descriptor descriptor{};
        descriptor.name = "standard";
        descriptor.vertex_shader = gpu::shader_variant{"materials/standard.hlsl"};
        descriptor.mesh_stage = true;
        descriptor.fragment_shader = gpu::shader_variant{"materials/standard.hlsl"};
        // Its fragment stage writes the depth pre-pass's surface target
        // (AE_SURFACE_PREPASS), as every material graph's does.
        descriptor.surface_prepass = true;
        // And the surface cache's capture of a card (AE_SURFACE_CAPTURE).
        descriptor.surface_capture = true;

        // Position+uv+normal+tangent stream; the layout helper bakes the
        // attribute offsets that match vertex_position_uv_normal_tangent.
        // A variant without HAS_TANGENTS drops the tangent attribute and
        // reads the position+uv+normal prefix instead.
        gpu::vertex_buffer_layout vertex_layout = tangent_vertex_layout();
        vertex_layout.stride = 0;
        descriptor.vertex_layouts.push_back(vertex_layout);
        descriptor.required_vertex_format = assets::vertex_format::position_uv_normal_tangent;
        descriptor.vertex_format_without_tangents = assets::vertex_format::position_uv_normal;
        descriptor.tangent_location = tangent_location;

        // The per-draw layout (slot 1) is the draw-data group every mesh
        // draw binds: the draw records, indexed by the pushed draw index,
        // and the joint palettes (draw_data.hpp).
        descriptor.draw_layout = draw_data_layout_descriptor();
        descriptor.frame_layout = frame_layout;

        // Skinning (the SKINNED keyword): the joint indices, fetched as a
        // uvec4 of the record's four uint16 values, and the four weights,
        // read after the tangent of vertex_position_uv_normal_tangent_skin;
        // the per-draw group holds the joint-matrix storage buffer the
        // vertex stage reads. Only the vertex stage declares it. Each
        // skinned draw binds a group of its own over its palette (see
        // mesh_draw_builder).
        using skin_vertex = assets::vertex_position_uv_normal_tangent_skin;
        gpu::vertex_attribute joints_attribute{
            joints_location, 4, gpu::scalar_type::uint16, static_cast<uint32_t>(offsetof(skin_vertex, joints))};
        joints_attribute.normalized = false;
        descriptor.skin_attributes.push_back(joints_attribute);
        descriptor.skin_attributes.push_back(
            {weights_location, 4, gpu::scalar_type::float32, static_cast<uint32_t>(offsetof(skin_vertex, weights))});
        descriptor.skinned_vertex_format = assets::vertex_format::position_uv_normal_tangent_skin;

        // Instancing (the INSTANCED keyword): each instance's model matrix,
        // one column per attribute, and its tint, from the per-instance
        // stream an instanced mesh binds at vertex slot 1.
        auto& instance_layout = descriptor.instance_layout;
        instance_layout.stride = static_cast<uint32_t>(sizeof(mesh_instance));
        instance_layout.step_mode = gpu::vertex_step_mode::instance;
        constexpr uint32_t column_size = sizeof(core::math::vec4);
        for (uint32_t column = 0; column < 4; ++column)
        {
            instance_layout.attributes.push_back(
                {instance_model_location + column, 4, gpu::scalar_type::float32, column * column_size});
        }
        instance_layout.attributes.push_back({instance_tint_location,
                                              4,
                                              gpu::scalar_type::float32,
                                              static_cast<uint32_t>(offsetof(mesh_instance, color))});

        // Per-material layout (slot 2): the params UBO plus the PBR
        // samplers, all owned by each instance. The layout is the same
        // for every variant; a variant simply leaves unused slots
        // unsampled.
        auto& material_layout = descriptor.material_layout;
        material_layout.entries.push_back({gpu::shader_bindings::material_params, gpu::binding_kind::uniform_buffer});
        material_layout.entries.push_back({gpu::shader_bindings::material_albedo_map, gpu::binding_kind::texture});
        material_layout.entries.push_back({gpu::shader_bindings::material_normal_map, gpu::binding_kind::texture});
        material_layout.entries.push_back({gpu::shader_bindings::material_metalness_map, gpu::binding_kind::texture});
        material_layout.entries.push_back({gpu::shader_bindings::material_roughness_map, gpu::binding_kind::texture});
        material_layout.entries.push_back({gpu::shader_bindings::material_emissive_map, gpu::binding_kind::texture});
        material_layout.entries.push_back({gpu::shader_bindings::material_occlusion_map, gpu::binding_kind::texture});
        // irradiance and prefiltered are samplerCube; flag them so a
        // backend that placeholders an unbound slot picks a cube, not a
        // 2D, texture when no environment is attached. brdfLut, the shading
        // tables, is 2D.
        gpu::bind_group_layout_entry irradiance_entry{gpu::shader_bindings::material_irradiance_map,
                                                      gpu::binding_kind::texture};
        irradiance_entry.dimension = gpu::texture_dimension::cube;
        material_layout.entries.push_back(irradiance_entry);
        gpu::bind_group_layout_entry prefiltered_entry{gpu::shader_bindings::material_prefiltered_map,
                                                       gpu::binding_kind::texture};
        prefiltered_entry.dimension = gpu::texture_dimension::cube;
        material_layout.entries.push_back(prefiltered_entry);
        material_layout.entries.push_back({gpu::shader_bindings::material_brdf_lut, gpu::binding_kind::texture});
        // The glTF extension maps: the first brings the sampler they are
        // all read through, the others none of their own (see
        // set_specular_map), so they add one sampler binding between them.
        material_layout.entries.push_back({gpu::shader_bindings::material_specular_map, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry specular_color_entry{gpu::shader_bindings::material_specular_color_map,
                                                          gpu::binding_kind::texture};
        specular_color_entry.own_sampler = false;
        material_layout.entries.push_back(specular_color_entry);
        for (const uint32_t binding : {gpu::shader_bindings::material_clearcoat_map,
                                       gpu::shader_bindings::material_clearcoat_roughness_map,
                                       gpu::shader_bindings::material_clearcoat_normal_map,
                                       gpu::shader_bindings::material_sheen_color_map,
                                       gpu::shader_bindings::material_sheen_roughness_map,
                                       gpu::shader_bindings::material_anisotropy_map,
                                       gpu::shader_bindings::material_transmission_map,
                                       gpu::shader_bindings::material_thickness_map,
                                       gpu::shader_bindings::material_diffuse_transmission_map,
                                       gpu::shader_bindings::material_diffuse_transmission_color_map})
        {
            gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::texture};
            entry.own_sampler = false;
            material_layout.entries.push_back(entry);
        }

        // Where the device has the bindless tier, every instance's params
        // and map indices live in the template's record table instead, so
        // draws of different instances share their bindings.
        descriptor.material_record_size = sizeof(standard_record);
        // A transparent instance may blend order-independently
        // (shaders/include/order_independent.hlsli), as may the material
        // graphs, whose templates start from this descriptor.
        descriptor.order_independent = true;
        // A transparent instance may cast a translucent shadow through the
        // shadow passes' own alpha-tested pipeline, which reads this
        // block, and the material graphs through their own casters.
        descriptor.translucent_shadow = true;

        descriptor.topology = gpu::primitive_topology::triangles;
        return descriptor;
    }

    std::shared_ptr<material_template> standard_material::create_template(gpu::device& device,
                                                                          gpu::bind_group_layout frame_layout)
    {
        return std::make_shared<material_template>(device, template_descriptor(frame_layout));
    }

    standard_material::standard_material(std::shared_ptr<material_template> tmpl)
        // Opaque lit surface: depth tested and written, no blending. The
        // tangent keyword is on until set_tangents says otherwise.
        : material(std::move(tmpl), material_params{}, keywords_default)
    {
        gpu::buffer_descriptor ubo_descriptor{};
        ubo_descriptor.size = material_ubo_size;
        ubo_descriptor.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
        ubo_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
        m_material_ubo = device().create_buffer(ubo_descriptor);

        rebuild_bind_group();
    }

    standard_material::~standard_material()
    {
        standard_subsurface_profiles().release(m_subsurface_profile);
        // Drop the bind group before the buffers / textures it
        // references.
        release_per_material_bind_group();
        release_slot(m_anisotropy_map);
        release_slot(m_diffuse_transmission_color_map);
        release_slot(m_diffuse_transmission_map);
        release_slot(m_thickness_map);
        release_slot(m_transmission_map);
        release_slot(m_sheen_roughness_map);
        release_slot(m_sheen_color_map);
        release_slot(m_clearcoat_normal_map);
        release_slot(m_clearcoat_roughness_map);
        release_slot(m_clearcoat_map);
        release_slot(m_specular_color_map);
        release_slot(m_specular_map);
        release_slot(m_orm_map);
        release_slot(m_occlusion_map);
        release_slot(m_emissive_map);
        release_slot(m_roughness_map);
        release_slot(m_metalness_map);
        release_slot(m_normal_map);
        release_slot(m_albedo_map);
        if (m_material_ubo.valid())
        {
            device().destroy(m_material_ubo);
            m_material_ubo = {};
        }
    }

    void standard_material::set_base_color(const assets::color& color)
    {
        m_base_color = color;
        upload_params();
    }

    void standard_material::set_metalness(float metalness)
    {
        m_metalness = metalness;
        upload_params();
    }

    void standard_material::set_roughness(float roughness)
    {
        m_roughness = roughness;
        upload_params();
    }

    void standard_material::set_emissive(const assets::color& color)
    {
        m_emissive = color;
        upload_params();
    }

    void standard_material::set_emissive_intensity(float intensity)
    {
        m_emissive_intensity = intensity;
        upload_params();
    }

    void standard_material::set_surface(const surface_values& values)
    {
        m_base_color = values.base_color;
        m_metalness = values.metalness;
        m_roughness = values.roughness;
        m_emissive = values.emissive;
        m_emissive_intensity = values.emissive_intensity;
        m_occlusion_strength = values.occlusion_strength;
        m_ibl_intensity = values.ibl_intensity;
        m_ior = held_ior(values.ior);
        m_specular_factor = held_specular_factor(values.specular_factor);
        m_specular_color = held_specular_color(values.specular_color);
        m_clearcoat_factor = held_clearcoat_value(values.clearcoat_factor);
        m_clearcoat_roughness = held_clearcoat_value(values.clearcoat_roughness);
        m_sheen_color = held_sheen_color(values.sheen_color);
        m_sheen_roughness = held_clearcoat_value(values.sheen_roughness);
        m_anisotropy_strength = held_clearcoat_value(values.anisotropy_strength);
        m_anisotropy_rotation = held_rotation(values.anisotropy_rotation);
        m_subsurface_color = held_sheen_color(values.subsurface_color);
        m_subsurface_radius = held_subsurface_radius(values.subsurface_radius);
        update_subsurface_profile();
        m_transmission_factor = held_clearcoat_value(values.transmission_factor);
        m_thickness = held_thickness(values.thickness);
        m_attenuation_distance = held_attenuation_distance(values.attenuation_distance);
        m_attenuation_color = held_unit_color(values.attenuation_color);
        m_diffuse_transmission_factor = held_clearcoat_value(values.diffuse_transmission_factor);
        m_diffuse_transmission_color = held_unit_color(values.diffuse_transmission_color);
        update_keywords();
        upload_params();
    }

    void standard_material::set_albedo_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_albedo_map, image, space);
    }

    void standard_material::set_albedo_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_albedo_map, std::move(texture));
    }

    void standard_material::set_albedo_map(std::shared_ptr<texture_asset> texture,
                                           const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_albedo_map, std::move(texture), sampler);
    }

    void standard_material::clear_albedo_map()
    {
        clear_slot(m_albedo_map);
    }

    void standard_material::set_normal_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_normal_map, image, space);
    }

    void standard_material::set_normal_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_normal_map, std::move(texture));
    }

    void standard_material::set_normal_map(std::shared_ptr<texture_asset> texture,
                                           const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_normal_map, std::move(texture), sampler);
    }

    void standard_material::clear_normal_map()
    {
        clear_slot(m_normal_map);
    }

    void standard_material::set_metalness_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_metalness_map, image, space);
    }

    void standard_material::set_metalness_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_metalness_map, std::move(texture));
    }

    void standard_material::set_metalness_map(std::shared_ptr<texture_asset> texture,
                                              const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_metalness_map, std::move(texture), sampler);
    }

    void standard_material::clear_metalness_map()
    {
        clear_slot(m_metalness_map);
    }

    void standard_material::set_roughness_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_roughness_map, image, space);
    }

    void standard_material::set_roughness_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_roughness_map, std::move(texture));
    }

    void standard_material::set_roughness_map(std::shared_ptr<texture_asset> texture,
                                              const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_roughness_map, std::move(texture), sampler);
    }

    void standard_material::clear_roughness_map()
    {
        clear_slot(m_roughness_map);
    }

    void standard_material::set_occlusion_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_occlusion_map, image, space);
    }

    void standard_material::set_occlusion_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_occlusion_map, std::move(texture));
    }

    void standard_material::set_occlusion_map(std::shared_ptr<texture_asset> texture,
                                              const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_occlusion_map, std::move(texture), sampler);
    }

    void standard_material::clear_occlusion_map()
    {
        clear_slot(m_occlusion_map);
    }

    void standard_material::set_orm_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_orm_map, image, space);
    }

    void standard_material::set_orm_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_orm_map, std::move(texture));
    }

    void standard_material::set_orm_map(std::shared_ptr<texture_asset> texture, const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_orm_map, std::move(texture), sampler);
    }

    void standard_material::clear_orm_map()
    {
        clear_slot(m_orm_map);
    }

    void standard_material::set_occlusion_strength(float strength)
    {
        m_occlusion_strength = strength;
        upload_params();
    }

    void standard_material::set_ior(float ior)
    {
        m_ior = held_ior(ior);
        upload_params();
    }

    float standard_material::ior() const noexcept
    {
        return m_ior;
    }

    float standard_material::dielectric_f0(float ior) noexcept
    {
        const double ratio = (static_cast<double>(ior) - 1.0) / (static_cast<double>(ior) + 1.0);
        return static_cast<float>(ratio * ratio);
    }

    void standard_material::set_specular_factor(float factor)
    {
        m_specular_factor = held_specular_factor(factor);
        upload_params();
    }

    float standard_material::specular_factor() const noexcept
    {
        return m_specular_factor;
    }

    void standard_material::set_specular_color(const core::math::vec3& color)
    {
        m_specular_color = held_specular_color(color);
        upload_params();
    }

    const core::math::vec3& standard_material::specular_color() const noexcept
    {
        return m_specular_color;
    }

    void standard_material::set_clearcoat_factor(float factor)
    {
        m_clearcoat_factor = held_clearcoat_value(factor);
        update_keywords();
        upload_params();
    }

    float standard_material::clearcoat_factor() const noexcept
    {
        return m_clearcoat_factor;
    }

    void standard_material::set_clearcoat_roughness(float roughness)
    {
        m_clearcoat_roughness = held_clearcoat_value(roughness);
        upload_params();
    }

    float standard_material::clearcoat_roughness() const noexcept
    {
        return m_clearcoat_roughness;
    }

    void standard_material::set_sheen_color(const core::math::vec3& color)
    {
        m_sheen_color = held_sheen_color(color);
        update_keywords();
        upload_params();
    }

    const core::math::vec3& standard_material::sheen_color() const noexcept
    {
        return m_sheen_color;
    }

    void standard_material::set_sheen_roughness(float roughness)
    {
        m_sheen_roughness = held_clearcoat_value(roughness);
        upload_params();
    }

    float standard_material::sheen_roughness() const noexcept
    {
        return m_sheen_roughness;
    }

    void standard_material::set_anisotropy_strength(float strength)
    {
        m_anisotropy_strength = held_clearcoat_value(strength);
        update_keywords();
        upload_params();
    }

    float standard_material::anisotropy_strength() const noexcept
    {
        return m_anisotropy_strength;
    }

    void standard_material::set_anisotropy_rotation(float radians)
    {
        m_anisotropy_rotation = held_rotation(radians);
        upload_params();
    }

    float standard_material::anisotropy_rotation() const noexcept
    {
        return m_anisotropy_rotation;
    }

    void standard_material::set_subsurface_color(const core::math::vec3& color)
    {
        m_subsurface_color = held_sheen_color(color);
        update_subsurface_profile();
        update_keywords();
        upload_params();
    }

    const core::math::vec3& standard_material::subsurface_color() const noexcept
    {
        return m_subsurface_color;
    }

    void standard_material::set_subsurface_radius(float radius)
    {
        m_subsurface_radius = held_subsurface_radius(radius);
        update_subsurface_profile();
        update_keywords();
        upload_params();
    }

    float standard_material::subsurface_radius() const noexcept
    {
        return m_subsurface_radius;
    }

    uint32_t standard_material::subsurface_profile() const noexcept
    {
        return m_subsurface_profile;
    }

    void standard_material::update_subsurface_profile()
    {
        // The new hold comes before the old one goes, so a profile this
        // material alone holds keeps its number when nothing changed.
        const uint32_t profile = standard_subsurface_profiles().acquire(m_subsurface_color, m_subsurface_radius);
        standard_subsurface_profiles().release(m_subsurface_profile);
        m_subsurface_profile = profile;
    }

    void standard_material::set_transmission_factor(float factor)
    {
        m_transmission_factor = held_clearcoat_value(factor);
        update_keywords();
        upload_params();
    }

    float standard_material::transmission_factor() const noexcept
    {
        return m_transmission_factor;
    }

    void standard_material::set_thickness(float thickness)
    {
        m_thickness = held_thickness(thickness);
        update_keywords();
        upload_params();
    }

    float standard_material::thickness() const noexcept
    {
        return m_thickness;
    }

    void standard_material::set_attenuation_distance(float distance)
    {
        m_attenuation_distance = held_attenuation_distance(distance);
        upload_params();
    }

    float standard_material::attenuation_distance() const noexcept
    {
        return m_attenuation_distance;
    }

    void standard_material::set_attenuation_color(const core::math::vec3& color)
    {
        m_attenuation_color = held_unit_color(color);
        upload_params();
    }

    const core::math::vec3& standard_material::attenuation_color() const noexcept
    {
        return m_attenuation_color;
    }

    void standard_material::set_diffuse_transmission_factor(float factor)
    {
        m_diffuse_transmission_factor = held_clearcoat_value(factor);
        update_keywords();
        upload_params();
    }

    float standard_material::diffuse_transmission_factor() const noexcept
    {
        return m_diffuse_transmission_factor;
    }

    void standard_material::set_diffuse_transmission_color(const core::math::vec3& color)
    {
        m_diffuse_transmission_color = held_unit_color(color);
        upload_params();
    }

    const core::math::vec3& standard_material::diffuse_transmission_color() const noexcept
    {
        return m_diffuse_transmission_color;
    }

    void standard_material::set_transmission_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_transmission_map, image, space);
    }

    void standard_material::set_transmission_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_transmission_map, std::move(texture));
    }

    void standard_material::set_transmission_map(std::shared_ptr<texture_asset> texture,
                                                 const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_transmission_map, std::move(texture), sampler);
    }

    void standard_material::clear_transmission_map()
    {
        clear_slot(m_transmission_map);
    }

    void standard_material::set_thickness_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_thickness_map, image, space);
    }

    void standard_material::set_thickness_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_thickness_map, std::move(texture));
    }

    void standard_material::set_thickness_map(std::shared_ptr<texture_asset> texture,
                                              const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_thickness_map, std::move(texture), sampler);
    }

    void standard_material::clear_thickness_map()
    {
        clear_slot(m_thickness_map);
    }

    void standard_material::set_diffuse_transmission_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_diffuse_transmission_map, image, space);
    }

    void standard_material::set_diffuse_transmission_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_diffuse_transmission_map, std::move(texture));
    }

    void standard_material::set_diffuse_transmission_map(std::shared_ptr<texture_asset> texture,
                                                         const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_diffuse_transmission_map, std::move(texture), sampler);
    }

    void standard_material::clear_diffuse_transmission_map()
    {
        clear_slot(m_diffuse_transmission_map);
    }

    void standard_material::set_diffuse_transmission_color_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_diffuse_transmission_color_map, image, space);
    }

    void standard_material::set_diffuse_transmission_color_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_diffuse_transmission_color_map, std::move(texture));
    }

    void standard_material::set_diffuse_transmission_color_map(std::shared_ptr<texture_asset> texture,
                                                               const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_diffuse_transmission_color_map, std::move(texture), sampler);
    }

    void standard_material::clear_diffuse_transmission_color_map()
    {
        clear_slot(m_diffuse_transmission_color_map);
    }

    void standard_material::set_clearcoat_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_clearcoat_map, image, space);
    }

    void standard_material::set_clearcoat_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_clearcoat_map, std::move(texture));
    }

    void standard_material::set_clearcoat_map(std::shared_ptr<texture_asset> texture,
                                              const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_clearcoat_map, std::move(texture), sampler);
    }

    void standard_material::clear_clearcoat_map()
    {
        clear_slot(m_clearcoat_map);
    }

    void standard_material::set_clearcoat_roughness_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_clearcoat_roughness_map, image, space);
    }

    void standard_material::set_clearcoat_roughness_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_clearcoat_roughness_map, std::move(texture));
    }

    void standard_material::set_clearcoat_roughness_map(std::shared_ptr<texture_asset> texture,
                                                        const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_clearcoat_roughness_map, std::move(texture), sampler);
    }

    void standard_material::clear_clearcoat_roughness_map()
    {
        clear_slot(m_clearcoat_roughness_map);
    }

    void standard_material::set_clearcoat_normal_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_clearcoat_normal_map, image, space);
    }

    void standard_material::set_clearcoat_normal_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_clearcoat_normal_map, std::move(texture));
    }

    void standard_material::set_clearcoat_normal_map(std::shared_ptr<texture_asset> texture,
                                                     const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_clearcoat_normal_map, std::move(texture), sampler);
    }

    void standard_material::clear_clearcoat_normal_map()
    {
        clear_slot(m_clearcoat_normal_map);
    }

    void standard_material::set_sheen_color_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_sheen_color_map, image, space);
    }

    void standard_material::set_sheen_color_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_sheen_color_map, std::move(texture));
    }

    void standard_material::set_sheen_color_map(std::shared_ptr<texture_asset> texture,
                                                const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_sheen_color_map, std::move(texture), sampler);
    }

    void standard_material::clear_sheen_color_map()
    {
        clear_slot(m_sheen_color_map);
    }

    void standard_material::set_sheen_roughness_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_sheen_roughness_map, image, space);
    }

    void standard_material::set_sheen_roughness_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_sheen_roughness_map, std::move(texture));
    }

    void standard_material::set_sheen_roughness_map(std::shared_ptr<texture_asset> texture,
                                                    const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_sheen_roughness_map, std::move(texture), sampler);
    }

    void standard_material::clear_sheen_roughness_map()
    {
        clear_slot(m_sheen_roughness_map);
    }

    void standard_material::set_anisotropy_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_anisotropy_map, image, space);
    }

    void standard_material::set_anisotropy_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_anisotropy_map, std::move(texture));
    }

    void standard_material::set_anisotropy_map(std::shared_ptr<texture_asset> texture,
                                               const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_anisotropy_map, std::move(texture), sampler);
    }

    void standard_material::clear_anisotropy_map()
    {
        clear_slot(m_anisotropy_map);
    }

    void standard_material::set_specular_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_specular_map, image, space);
    }

    void standard_material::set_specular_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_specular_map, std::move(texture));
    }

    void standard_material::set_specular_map(std::shared_ptr<texture_asset> texture,
                                             const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_specular_map, std::move(texture), sampler);
    }

    void standard_material::clear_specular_map()
    {
        clear_slot(m_specular_map);
    }

    void standard_material::set_specular_color_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_specular_color_map, image, space);
    }

    void standard_material::set_specular_color_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_specular_color_map, std::move(texture));
    }

    void standard_material::set_specular_color_map(std::shared_ptr<texture_asset> texture,
                                                   const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_specular_color_map, std::move(texture), sampler);
    }

    void standard_material::clear_specular_color_map()
    {
        clear_slot(m_specular_color_map);
    }

    void standard_material::set_emissive_map(const assets::image& image, assets::color_space space)
    {
        set_slot_image(m_emissive_map, image, space);
    }

    void standard_material::set_emissive_map(std::shared_ptr<texture_asset> texture)
    {
        set_slot_asset(m_emissive_map, std::move(texture));
    }

    void standard_material::set_emissive_map(std::shared_ptr<texture_asset> texture,
                                             const assets::texture_sampler& sampler)
    {
        set_slot_asset(m_emissive_map, std::move(texture), sampler);
    }

    void standard_material::clear_emissive_map()
    {
        clear_slot(m_emissive_map);
    }

    gpu::texture standard_material::map_slot::handle() const
    {
        return asset != nullptr ? asset->texture : owned; // NOLINT(clang-analyzer-core.NonNullParamChecker): checked
    }

    bool standard_material::map_slot::bound() const
    {
        return asset != nullptr || owned.valid();
    }

    void standard_material::release_slot(map_slot& slot)
    {
        release_map(slot.owned);
        slot.asset.reset();
        slot.generation = 0;
        // The native sampler stays in the device's sampler cache, so a bind
        // group that still names it reads it until it is rebuilt.
        if (slot.sampler.valid())
        {
            device().destroy(slot.sampler);
            slot.sampler = {};
        }
        slot.sampling = {};
    }

    void standard_material::set_slot_image(map_slot& slot, const assets::image& image, assets::color_space space)
    {
        release_slot(slot);
        slot.owned = upload_map(image, space);
        rebuild_bind_group();
    }

    void standard_material::set_slot_asset(map_slot& slot,
                                           std::shared_ptr<texture_asset> texture,
                                           const assets::texture_sampler& sampling)
    {
        if (texture == nullptr)
        {
            clear_slot(slot);
            return;
        }
        release_slot(slot);
        slot.asset = std::move(texture);
        slot.sampling = sampling;
        if (sampling != assets::texture_sampler{})
        {
            auto& gpu = device();
            slot.sampler =
                gpu.create_sampler(map_sampler_descriptor(sampling, gpu.texture_anisotropy(), gpu.texture_lod_bias()));
        }
        rebuild_bind_group();
    }

    gpu::sampler_descriptor
    standard_material::map_sampler_descriptor(const assets::texture_sampler& sampler, float anisotropy, float lod_bias)
    {
        const auto address = [](assets::texture_wrap wrap)
        {
            switch (wrap)
            {
            case assets::texture_wrap::clamp_to_edge:
                return gpu::address_mode::clamp_edge;
            case assets::texture_wrap::mirrored_repeat:
                return gpu::address_mode::mirrored_repeat;
            case assets::texture_wrap::repeat:
                break;
            }
            return gpu::address_mode::repeat;
        };
        const auto filter = [](assets::texture_filter value)
        { return value == assets::texture_filter::nearest ? gpu::filter_mode::nearest : gpu::filter_mode::linear; };

        gpu::sampler_descriptor descriptor{};
        descriptor.address_u = address(sampler.wrap_u);
        descriptor.address_v = address(sampler.wrap_v);
        descriptor.address_w = gpu::address_mode::repeat;
        descriptor.mag_filter = filter(sampler.mag_filter);
        descriptor.min_filter = filter(sampler.min_filter);
        switch (sampler.mip_filter)
        {
        case assets::texture_mip_filter::none:
            descriptor.mipmap = gpu::mipmap_mode::none;
            break;
        case assets::texture_mip_filter::nearest:
            descriptor.mipmap = gpu::mipmap_mode::nearest;
            break;
        case assets::texture_mip_filter::linear:
            descriptor.mipmap = gpu::mipmap_mode::linear;
            break;
        }
        const bool trilinear = sampler.mag_filter == assets::texture_filter::linear &&
                               sampler.min_filter == assets::texture_filter::linear &&
                               sampler.mip_filter == assets::texture_mip_filter::linear;
        descriptor.max_anisotropy = trilinear ? anisotropy : 1.0f;
        descriptor.lod_bias = sampler.mip_filter != assets::texture_mip_filter::none ? lod_bias : 0.0f;
        return descriptor;
    }

    void standard_material::clear_slot(map_slot& slot)
    {
        if (!slot.bound())
        {
            return;
        }
        release_slot(slot);
        rebuild_bind_group();
    }

    void standard_material::collect_texture_assets(std::vector<const texture_asset*>& out) const
    {
        material::collect_texture_assets(out);
        for (const map_slot* slot : {&m_albedo_map,
                                     &m_normal_map,
                                     &m_metalness_map,
                                     &m_roughness_map,
                                     &m_emissive_map,
                                     &m_occlusion_map,
                                     &m_orm_map,
                                     &m_specular_map,
                                     &m_specular_color_map,
                                     &m_clearcoat_map,
                                     &m_clearcoat_roughness_map,
                                     &m_clearcoat_normal_map,
                                     &m_sheen_color_map,
                                     &m_sheen_roughness_map,
                                     &m_anisotropy_map,
                                     &m_transmission_map,
                                     &m_thickness_map,
                                     &m_diffuse_transmission_map,
                                     &m_diffuse_transmission_color_map})
        {
            if (slot->asset != nullptr)
            {
                out.push_back(slot->asset.get());
            }
        }
    }

    bool standard_material::refresh_texture_assets()
    {
        const std::array<const map_slot*, 19> slots = {&m_albedo_map,
                                                       &m_normal_map,
                                                       &m_metalness_map,
                                                       &m_roughness_map,
                                                       &m_emissive_map,
                                                       &m_occlusion_map,
                                                       &m_orm_map,
                                                       &m_specular_map,
                                                       &m_specular_color_map,
                                                       &m_clearcoat_map,
                                                       &m_clearcoat_roughness_map,
                                                       &m_clearcoat_normal_map,
                                                       &m_sheen_color_map,
                                                       &m_sheen_roughness_map,
                                                       &m_anisotropy_map,
                                                       &m_transmission_map,
                                                       &m_thickness_map,
                                                       &m_diffuse_transmission_map,
                                                       &m_diffuse_transmission_color_map};
        const bool stale = std::any_of(
            slots.begin(),
            slots.end(),
            [](const map_slot* slot) { return slot->asset != nullptr && slot->asset->generation != slot->generation; });
        if (!stale)
        {
            return false;
        }
        rebuild_bind_group();
        return true;
    }

    void standard_material::set_environment(const environment_probe& env)
    {
        m_environment = &env;
        rebuild_bind_group();
    }

    void standard_material::clear_environment()
    {
        if (m_environment == nullptr)
        {
            return;
        }
        m_environment = nullptr;
        rebuild_bind_group();
    }

    void standard_material::set_ibl_intensity(float intensity)
    {
        m_ibl_intensity = intensity;
        upload_params();
    }

    void standard_material::set_tangents(bool enabled)
    {
        if (m_tangents == enabled)
        {
            return;
        }
        m_tangents = enabled;
        update_keywords();
    }

    void standard_material::set_skinned(bool enabled)
    {
        if (m_skinned == enabled)
        {
            return;
        }
        m_skinned = enabled;
        update_keywords();
    }

    void standard_material::set_instanced(bool enabled)
    {
        if (m_instanced == enabled)
        {
            return;
        }
        m_instanced = enabled;
        update_keywords();
    }

    bool standard_material::instanced() const
    {
        return m_instanced;
    }

    void standard_material::set_alpha_test(bool enabled)
    {
        if (m_alpha_test == enabled)
        {
            return;
        }
        m_alpha_test = enabled;
        update_keywords();
    }

    void standard_material::set_alpha_cutoff(float cutoff)
    {
        m_alpha_cutoff = cutoff;
        upload_params();
    }

    bool standard_material::alpha_test() const
    {
        return m_alpha_test;
    }

    float standard_material::alpha_cutoff() const
    {
        return m_alpha_cutoff;
    }

    bool standard_material::has_tangents() const
    {
        return (keywords() & keyword_bit(material_keyword::has_tangents)) != 0;
    }

    bool standard_material::uses_orm_map() const
    {
        return (keywords() & keyword_bit(material_keyword::use_orm_map)) != 0;
    }

    namespace
    {
        template<typename Slot>
        standard_material::sampled_map sampled_slot(const Slot& slot)
        {
            standard_material::sampled_map map{};
            if (slot.bound())
            {
                map.texture = slot.handle();
                map.sampler = slot.sampler;
                map.sampling = slot.sampling;
            }
            return map;
        }
    } // namespace

    standard_material::sampled_map standard_material::sampled_albedo_map() const
    {
        return sampled_slot(m_albedo_map);
    }

    standard_material::sampled_map standard_material::sampled_normal_map() const
    {
        return sampled_slot(m_normal_map);
    }

    standard_material::sampled_map standard_material::sampled_metalness_map() const
    {
        return sampled_slot(m_orm_map.bound() ? m_orm_map : m_metalness_map);
    }

    standard_material::sampled_map standard_material::sampled_roughness_map() const
    {
        return m_orm_map.bound() ? sampled_map{} : sampled_slot(m_roughness_map);
    }

    standard_material::sampled_map standard_material::sampled_emissive_map() const
    {
        return sampled_slot(m_emissive_map);
    }

    void standard_material::on_params_changed()
    {
        upload_params();
    }

    void standard_material::update_keywords()
    {
        uint64_t mask = 0;
        if (m_tangents)
        {
            mask |= keyword_bit(material_keyword::has_tangents);
        }
        if (m_skinned)
        {
            mask |= keyword_bit(material_keyword::skinned);
        }
        if (m_instanced)
        {
            mask |= keyword_bit(material_keyword::instanced);
        }
        if (m_alpha_test)
        {
            mask |= keyword_bit(material_keyword::alpha_test);
        }
        if (m_albedo_map.bound())
        {
            mask |= keyword_bit(material_keyword::use_albedo_map);
        }
        // Normal mapping needs the tangent frame; without it the map
        // stays bound but the variant has no code to sample it.
        if (m_normal_map.bound() && m_tangents)
        {
            mask |= keyword_bit(material_keyword::use_normal_map);
        }
        if (m_orm_map.bound())
        {
            // The packed map supersedes the two single-channel ones, so
            // their keywords stay off and no extra variant is compiled.
            mask |= keyword_bit(material_keyword::use_orm_map);
        }
        else
        {
            if (m_metalness_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_metallic_map);
            }
            if (m_roughness_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_roughness_map);
            }
        }
        // A separate occlusion map overrides the packed map's R channel,
        // so it stays independent of the ORM keyword.
        if (m_occlusion_map.bound())
        {
            mask |= keyword_bit(material_keyword::use_occlusion_map);
        }
        if (m_emissive_map.bound())
        {
            mask |= keyword_bit(material_keyword::use_emissive_map);
        }
        if (m_specular_map.bound())
        {
            mask |= keyword_bit(material_keyword::use_specular_map);
        }
        if (m_specular_color_map.bound())
        {
            mask |= keyword_bit(material_keyword::use_specular_color_map);
        }
        // The clear coat's maps are read only in its variant.
        if (m_clearcoat_factor > 0.0f)
        {
            mask |= keyword_bit(material_keyword::use_clearcoat);
            if (m_clearcoat_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_clearcoat_map);
            }
            if (m_clearcoat_roughness_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_clearcoat_roughness_map);
            }
            if (m_clearcoat_normal_map.bound() && m_tangents)
            {
                mask |= keyword_bit(material_keyword::use_clearcoat_normal_map);
            }
        }
        // The sheen's maps are read only in its variant.
        if (m_sheen_color.x > 0.0f || m_sheen_color.y > 0.0f || m_sheen_color.z > 0.0f)
        {
            mask |= keyword_bit(material_keyword::use_sheen);
            if (m_sheen_color_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_sheen_color_map);
            }
            if (m_sheen_roughness_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_sheen_roughness_map);
            }
        }
        // The anisotropy's map is read only in its variant.
        if (m_anisotropy_strength > 0.0f)
        {
            mask |= keyword_bit(material_keyword::use_anisotropy);
            if (m_anisotropy_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_anisotropy_map);
            }
        }
        if (m_subsurface_radius > 0.0f &&
            (m_subsurface_color.x > 0.0f || m_subsurface_color.y > 0.0f || m_subsurface_color.z > 0.0f))
        {
            mask |= keyword_bit(material_keyword::use_subsurface);
        }
        // The transmission's map and the volume are read only in its
        // variant, the volume's map only in the volume's.
        if (m_transmission_factor > 0.0f)
        {
            mask |= keyword_bit(material_keyword::use_transmission);
            if (m_transmission_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_transmission_map);
            }
            if (m_thickness > 0.0f)
            {
                mask |= keyword_bit(material_keyword::use_volume);
                if (m_thickness_map.bound())
                {
                    mask |= keyword_bit(material_keyword::use_thickness_map);
                }
            }
        }
        // The diffuse transmission's maps are read only in its variant.
        if (m_diffuse_transmission_factor > 0.0f)
        {
            mask |= keyword_bit(material_keyword::use_diffuse_transmission);
            if (m_diffuse_transmission_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_diffuse_transmission_map);
            }
            if (m_diffuse_transmission_color_map.bound())
            {
                mask |= keyword_bit(material_keyword::use_diffuse_transmission_color_map);
            }
        }
        set_keywords(mask);
    }

    const standard_material::map_slot* standard_material::extension_sampler_slot() const
    {
        for (const map_slot* slot : {&m_specular_map,
                                     &m_specular_color_map,
                                     &m_clearcoat_map,
                                     &m_clearcoat_roughness_map,
                                     &m_clearcoat_normal_map,
                                     &m_sheen_color_map,
                                     &m_sheen_roughness_map,
                                     &m_anisotropy_map,
                                     &m_transmission_map,
                                     &m_thickness_map,
                                     &m_diffuse_transmission_map,
                                     &m_diffuse_transmission_color_map})
        {
            if (slot->bound())
            {
                return slot;
            }
        }
        return nullptr;
    }

    void standard_material::rebuild_bind_group()
    {
        auto& gpu = device();
        release_per_material_bind_group();

        gpu::bind_group_descriptor bg_descriptor{};
        bg_descriptor.layout = get_template().per_material_layout();

        gpu::binding_value ubo_slot{};
        ubo_slot.binding = gpu::shader_bindings::material_params;
        ubo_slot.kind = gpu::binding_kind::uniform_buffer;
        ubo_slot.buffer_value = m_material_ubo;
        bg_descriptor.entries.push_back(ubo_slot);

        // The metalness slot carries the packed ORM map when one is
        // bound; the USE_ORM_MAP variant reads roughness, metalness and
        // (absent a separate occlusion map) occlusion from it.
        // The specular slot carries the extension maps' sampler: when the
        // specular map is unbound it holds the first extension map that
        // is bound, whose sampler the others are read through; its keyword
        // is off then, so only that sampler is read from it. The other
        // extension slots have no sampler of their own.
        const map_slot* const extension = extension_sampler_slot();
        const std::array<std::tuple<uint32_t, const map_slot*, bool>, 18> maps = {{
            {gpu::shader_bindings::material_albedo_map, &m_albedo_map, true},
            {gpu::shader_bindings::material_normal_map, &m_normal_map, true},
            {gpu::shader_bindings::material_metalness_map, m_orm_map.bound() ? &m_orm_map : &m_metalness_map, true},
            {gpu::shader_bindings::material_roughness_map, &m_roughness_map, true},
            {gpu::shader_bindings::material_emissive_map, &m_emissive_map, true},
            {gpu::shader_bindings::material_occlusion_map, &m_occlusion_map, true},
            {gpu::shader_bindings::material_specular_map, extension, true},
            {gpu::shader_bindings::material_specular_color_map, &m_specular_color_map, false},
            {gpu::shader_bindings::material_clearcoat_map, &m_clearcoat_map, false},
            {gpu::shader_bindings::material_clearcoat_roughness_map, &m_clearcoat_roughness_map, false},
            {gpu::shader_bindings::material_clearcoat_normal_map, &m_clearcoat_normal_map, false},
            {gpu::shader_bindings::material_sheen_color_map, &m_sheen_color_map, false},
            {gpu::shader_bindings::material_sheen_roughness_map, &m_sheen_roughness_map, false},
            {gpu::shader_bindings::material_anisotropy_map, &m_anisotropy_map, false},
            {gpu::shader_bindings::material_transmission_map, &m_transmission_map, false},
            {gpu::shader_bindings::material_thickness_map, &m_thickness_map, false},
            {gpu::shader_bindings::material_diffuse_transmission_map, &m_diffuse_transmission_map, false},
            {gpu::shader_bindings::material_diffuse_transmission_color_map, &m_diffuse_transmission_color_map, false},
        }};
        // Remember which texture of each shared asset the group now
        // samples, so refresh_texture_assets notices when it is replaced.
        for (map_slot* slot : {&m_albedo_map,
                               &m_normal_map,
                               &m_metalness_map,
                               &m_roughness_map,
                               &m_emissive_map,
                               &m_occlusion_map,
                               &m_orm_map,
                               &m_specular_map,
                               &m_specular_color_map,
                               &m_clearcoat_map,
                               &m_clearcoat_roughness_map,
                               &m_clearcoat_normal_map,
                               &m_sheen_color_map,
                               &m_sheen_roughness_map,
                               &m_anisotropy_map,
                               &m_transmission_map,
                               &m_thickness_map,
                               &m_diffuse_transmission_map,
                               &m_diffuse_transmission_color_map})
        {
            slot->generation = slot->asset != nullptr ? slot->asset->generation : 0;
        }
        for (const auto& [binding, slot, own_sampler] : maps)
        {
            gpu::binding_value tex_slot{};
            tex_slot.binding = binding;
            tex_slot.kind = gpu::binding_kind::texture;
            tex_slot.texture_value = slot != nullptr ? slot->handle() : gpu::texture{};
            bg_descriptor.entries.push_back(tex_slot);
            // A map read with a sampling other than the default binds the
            // instance's sampler in place of its texture's own.
            if (own_sampler && slot != nullptr && slot->sampler.valid())
            {
                gpu::binding_value sampler_slot{};
                sampler_slot.binding = binding;
                sampler_slot.kind = gpu::binding_kind::sampler;
                sampler_slot.sampler_value = slot->sampler;
                bg_descriptor.entries.push_back(sampler_slot);
            }
        }

        // IBL set: bind the environment's cubes, or invalid handles when
        // none is attached. The iblParams flag gates the sampling, so the
        // dormant handles are never read — matching how the scene pass
        // leaves the shadow map invalid until a caster exists. The shading
        // tables (the BRDF table and the rect lights' LTC tables) are bound
        // either way.
        const std::array<std::pair<uint32_t, gpu::texture>, 3> ibl_maps = {{
            {gpu::shader_bindings::material_irradiance_map,
             m_environment != nullptr ? m_environment->irradiance() : gpu::texture{}},
            {gpu::shader_bindings::material_prefiltered_map,
             m_environment != nullptr ? m_environment->prefiltered() : gpu::texture{}},
            {gpu::shader_bindings::material_brdf_lut, get_template().shading_tables()},
        }};
        for (const auto& [binding, texture] : ibl_maps)
        {
            gpu::binding_value tex_slot{};
            tex_slot.binding = binding;
            tex_slot.kind = gpu::binding_kind::texture;
            tex_slot.texture_value = texture;
            bg_descriptor.entries.push_back(tex_slot);
        }

        m_per_material_bind_group = gpu.create_bind_group(bg_descriptor);

        update_keywords();
        upload_params();
    }

    void standard_material::upload_params()
    {
        static_assert(param_count == material_param_count, "m_uploaded holds the whole parameter block");
        std::array<float, material_param_count> payload{};
        payload[0] = static_cast<float>(m_base_color.r) / 255.0f;
        payload[1] = static_cast<float>(m_base_color.g) / 255.0f;
        payload[2] = static_cast<float>(m_base_color.b) / 255.0f;
        payload[3] = static_cast<float>(m_base_color.a) / 255.0f;
        payload[4] = static_cast<float>(m_emissive.r) / 255.0f;
        payload[5] = static_cast<float>(m_emissive.g) / 255.0f;
        payload[6] = static_cast<float>(m_emissive.b) / 255.0f;
        payload[7] = m_emissive_intensity;
        payload[8] = m_metalness;
        payload[9] = m_roughness;
        payload[10] = params().opacity;
        payload[11] = m_occlusion_strength;
        // iblParams row at offset 48 (float index 12): enable flag + the
        // intensity multiplier the shader applies to the ambient term.
        payload[12] = m_environment != nullptr ? 1.0f : 0.0f;
        payload[13] = m_ibl_intensity;
        payload[14] = m_alpha_cutoff;
        payload[15] = dielectric_f0(m_ior);
        payload[16] = m_specular_color.x;
        payload[17] = m_specular_color.y;
        payload[18] = m_specular_color.z;
        payload[19] = m_specular_factor;
        payload[20] = m_clearcoat_factor;
        payload[21] = m_clearcoat_roughness;
        payload[24] = m_sheen_color.x;
        payload[25] = m_sheen_color.y;
        payload[26] = m_sheen_color.z;
        payload[27] = m_sheen_roughness;
        payload[28] = m_anisotropy_strength;
        payload[29] = std::cos(m_anisotropy_rotation);
        payload[30] = std::sin(m_anisotropy_rotation);
        payload[31] = static_cast<float>(m_subsurface_profile);
        payload[32] = m_subsurface_color.x;
        payload[33] = m_subsurface_color.y;
        payload[34] = m_subsurface_color.z;
        payload[35] = m_subsurface_radius;
        payload[36] = m_transmission_factor;
        payload[37] = m_thickness;
        payload[38] = std::isfinite(m_attenuation_distance) ? 1.0f / m_attenuation_distance : 0.0f;
        payload[39] = m_ior;
        payload[40] = m_attenuation_color.x;
        payload[41] = m_attenuation_color.y;
        payload[42] = m_attenuation_color.z;
        payload[44] = m_diffuse_transmission_color.x;
        payload[45] = m_diffuse_transmission_color.y;
        payload[46] = m_diffuse_transmission_color.z;
        payload[47] = m_diffuse_transmission_factor;

        if (m_uploaded != payload)
        {
            device().write_buffer(m_material_ubo, payload.data(), material_ubo_size, 0);
            m_uploaded = payload;
        }

        if (!get_template().draws_by_index())
        {
            return;
        }
        // The same params and, for each map the group binds, its texture's
        // and its sampler's slots in the bindless tables (the instance's
        // sampler for a map read with a sampling other than the default,
        // else its texture's own); an unbound map names the device's
        // placeholder of its dimension, as the group binds it (though its
        // keyword, or for the environment's the IBL flag, keeps it from
        // being read).
        const map_slot* const metalness_slot = m_orm_map.bound() ? &m_orm_map : &m_metalness_map;
        const std::array<gpu::texture, record_map_count> record_maps = {
            m_albedo_map.handle(),
            m_normal_map.handle(),
            metalness_slot->handle(),
            m_roughness_map.handle(),
            m_emissive_map.handle(),
            m_occlusion_map.handle(),
            m_environment != nullptr ? m_environment->irradiance() : gpu::texture{},
            m_environment != nullptr ? m_environment->prefiltered() : gpu::texture{},
            get_template().shading_tables(),
            m_specular_map.handle(),
            m_specular_color_map.handle(),
            m_clearcoat_map.handle(),
            m_clearcoat_roughness_map.handle(),
            m_clearcoat_normal_map.handle(),
            m_sheen_color_map.handle(),
            m_sheen_roughness_map.handle(),
            m_anisotropy_map.handle(),
            gpu::texture{},
            m_transmission_map.handle(),
            m_thickness_map.handle(),
            m_diffuse_transmission_map.handle(),
            m_diffuse_transmission_color_map.handle(),
        };
        const std::array<const map_slot*, record_map_count> record_slots = {
            &m_albedo_map,
            &m_normal_map,
            metalness_slot,
            &m_roughness_map,
            &m_emissive_map,
            &m_occlusion_map,
            nullptr,
            nullptr,
            nullptr,
            &m_specular_map,
            &m_specular_color_map,
            &m_clearcoat_map,
            &m_clearcoat_roughness_map,
            &m_clearcoat_normal_map,
            &m_sheen_color_map,
            &m_sheen_roughness_map,
            &m_anisotropy_map,
            nullptr,
            &m_transmission_map,
            &m_thickness_map,
            &m_diffuse_transmission_map,
            &m_diffuse_transmission_color_map,
        };
        standard_record record{};
        record.params = payload;
        auto& gpu = device();
        for (std::size_t i = 0; i < record_map_count; ++i)
        {
            const bool cube = i == irradiance_map || i == prefiltered_map;
            const gpu::texture map =
                record_maps[i].valid()
                    ? record_maps[i]
                    : gpu.placeholder_texture(cube ? gpu::texture_dimension::cube : gpu::texture_dimension::d2);
            const map_slot* const slot = record_slots[i];
            record.maps[2 * i] = gpu.texture_bindless_index(map);
            record.maps[2 * i + 1] = slot != nullptr && slot->sampler.valid()
                                         ? gpu.sampler_bindless_index(slot->sampler)
                                         : gpu.texture_sampler_bindless_index(map);
        }
        write_record(std::as_bytes(std::span{&record, 1}));
    }
} // namespace rendering_engine
