// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/material_library.hpp>

#include <algorithm>
#include <cassert>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

#include <assets/material_graph.hpp>
#include <core/log.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/shader_library_generators.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/shading_tables.hpp>
#include <rendering_engine/materials/basic_material.hpp>
#include <rendering_engine/materials/grid_material.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/line_material.hpp>
#include <rendering_engine/materials/material_graph_template.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/phong_material.hpp>
#include <rendering_engine/materials/point_cloud_material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    // The instance factory of a built-in template: its own instance type.
    template<typename T>
    std::unique_ptr<rendering_engine::material> make_instance(std::shared_ptr<rendering_engine::material_template> tmpl)
    {
        return std::make_unique<T>(std::move(tmpl));
    }

    // Whether @p tmpl declares the environment's parameter and texture
    // slots (assets::material_graph_environment), which the library binds.
    bool declares_environment(const rendering_engine::material_template& tmpl)
    {
        namespace names = assets::material_graph_environment;
        const rendering_engine::material_parameter_member* parameter = tmpl.parameter_layout().find(names::parameter);
        if (parameter == nullptr || parameter->type != rendering_engine::material_parameter_type::float4)
        {
            return false;
        }
        const auto has_slot = [&tmpl](std::string_view name, rendering_engine::gpu::texture_dimension dimension)
        {
            const std::vector<rendering_engine::material_texture_slot>& slots = tmpl.texture_slots();
            return std::any_of(slots.begin(),
                               slots.end(),
                               [name, dimension](const rendering_engine::material_texture_slot& slot)
                               { return slot.name == name && slot.dimension == dimension; });
        };
        return has_slot(names::irradiance, rendering_engine::gpu::texture_dimension::cube) &&
               has_slot(names::prefiltered, rendering_engine::gpu::texture_dimension::cube) &&
               has_slot(names::brdf_table, rendering_engine::gpu::texture_dimension::d2);
    }
} // namespace

rendering_engine::material_library::material_library() = default;
rendering_engine::material_library::~material_library() = default;

void rendering_engine::material_library::init(gpu::device& device,
                                              gpu::bind_group_layout scene_frame_layout,
                                              gpu::bind_group_layout ui_frame_layout)
{
    // One template per type (shaders, layouts, the pipeline-variant cache)
    // against the per-frame layouts exposed by the passes, and the built-in
    // instance of each. The 3D templates reserve slot 0 for the scene_pass's
    // per-frame group; the ui template reserves it for the ui_pass's. Each
    // instance keeps its template alive; the standard template is also held
    // here so create_standard_material hands every extra instance the same
    // one.
    m_basic_material = std::make_unique<basic_material>(basic_material::create_template(device, scene_frame_layout));
    m_instanced_material =
        std::make_unique<instanced_material>(instanced_material::create_template(device, scene_frame_layout));
    m_phong_material = std::make_unique<phong_material>(phong_material::create_template(device, scene_frame_layout));
    m_shading_tables = std::make_unique<shading_tables>(device);
    m_standard_template = standard_material::create_template(device, scene_frame_layout);
    m_standard_template->set_shading_tables(m_shading_tables->texture());
    m_standard_material = std::make_unique<standard_material>(m_standard_template);
    m_point_cloud_material =
        std::make_unique<point_cloud_material>(point_cloud_material::create_template(device, scene_frame_layout));
    // The scene lines and the depth-disabled debug lines (which always
    // read on top in the depth-less debug pass) are two instances of one
    // line template, bound to two pipeline variants; the template is held
    // here too so create_line_material hands further instances the same
    // one.
    m_line_template = line_material::create_template(device, scene_frame_layout);
    m_line_material = std::make_unique<line_material>(m_line_template);
    m_debug_line_material = std::make_unique<line_material>(m_line_template, /*depth_tested=*/false);
    // Analytic infinite-grid material; shares the scene per-frame layout.
    m_grid_material = std::make_unique<grid_material>(grid_material::create_template(device, scene_frame_layout));
    m_ui_material = std::make_unique<ui_material>(ui_material::create_template(device, ui_frame_layout));
    m_ui_text_material = std::make_unique<ui_material>(
        ui_material::create_template(device, ui_frame_layout, ui_shading::distance_field));
    m_device = &device;
    m_scene_frame_layout = scene_frame_layout;

    // A material graph's shader is generated from the graph by the shader
    // library, so a template, a hot reload and the precompiled variants'
    // keys all read the same text. The generator refers to this library,
    // so quit removes it.
    gpu::shader_library::register_generator(assets::material_graph_shader_extension,
                                            assets::material_graph_extension,
                                            [this](std::string_view graph_path, std::string_view text)
                                            { return generate_graph_source(graph_path, text); });

    // Every built-in template is registered by name, as a game's are, so
    // create_material makes an instance of any of them.
    add_template(m_basic_material->get_template_handle(), make_instance<basic_material>);
    add_template(m_instanced_material->get_template_handle(), make_instance<instanced_material>);
    add_template(m_phong_material->get_template_handle(), make_instance<phong_material>);
    add_template(m_standard_template, make_instance<standard_material>);
    add_template(m_point_cloud_material->get_template_handle(), make_instance<point_cloud_material>);
    add_template(m_line_template, make_instance<line_material>);
    add_template(m_grid_material->get_template_handle(), make_instance<grid_material>);
    add_template(m_ui_material->get_template_handle(), make_instance<ui_material>);
    add_template(m_ui_text_material->get_template_handle(), make_instance<ui_material>);

    LOG_INF("Rendering Engine: basic_material, instanced_material, phong_material, standard_material, "
            "point_cloud_material, "
            "line_material and the ui materials constructed");
}

void rendering_engine::material_library::quit()
{
    if (m_device != nullptr)
    {
        gpu::shader_library::register_generator(
            assets::material_graph_shader_extension, assets::material_graph_extension, {});
    }
    // The instances own pipelines that reference the device; release them
    // before the device tears its pools down.
    m_ui_material.reset();
    m_ui_text_material.reset();
    m_grid_material.reset();
    m_debug_line_material.reset();
    m_line_material.reset();
    m_point_cloud_material.reset();
    m_standard_material.reset();
    m_phong_material.reset();
    m_instanced_material.reset();
    m_basic_material.reset();
    // The other templates went with their last instance above, unless a
    // registration holds them; the registry and the standard and line
    // templates must go before the device.
    m_templates.clear();
    m_line_template.reset();
    m_standard_template.reset();
    m_shading_tables.reset();
    m_environment = nullptr;
    m_device = nullptr;
}

bool rendering_engine::material_library::add_template(std::shared_ptr<material_template> tmpl,
                                                      instance_factory create,
                                                      std::string graph)
{
    const std::string name = tmpl->name();
    const bool environment = declares_environment(*tmpl);
    return m_templates
        .try_emplace(name,
                     registered_template{std::move(tmpl), std::move(create), std::move(graph), {}, {}, environment})
        .second;
}

std::shared_ptr<rendering_engine::material_template>
rendering_engine::material_library::register_template(material_template_descriptor descriptor)
{
    if (m_device == nullptr)
    {
        LOG_ERR("material_library: cannot register the material template '%s' before the renderer is initialised",
                descriptor.name.c_str());
        return nullptr;
    }
    if (m_templates.find(descriptor.name) != m_templates.end())
    {
        LOG_ERR("material_library: a material template named '%s' is registered already", descriptor.name.c_str());
        return nullptr;
    }

    // What the renderer owns: the scene pass's per-frame group, the
    // draw-data group, and the vertex layout of a named format.
    if (!descriptor.frame_layout.valid() && !descriptor.fullscreen)
    {
        descriptor.frame_layout = m_scene_frame_layout;
    }
    if (descriptor.draw_layout.entries.empty())
    {
        descriptor.draw_layout = draw_data_layout_descriptor();
    }
    if (descriptor.vertex_layouts.empty())
    {
        if (const std::optional<material_vertex_input> input =
                material_vertex_layout(descriptor.required_vertex_format))
        {
            descriptor.vertex_layouts.push_back(input->layout);
            descriptor.tangent_location = input->tangent_location;
            if (descriptor.vertex_format_without_tangents == assets::vertex_format::custom)
            {
                descriptor.vertex_format_without_tangents = input->without_tangents;
            }
        }
    }
    if (std::optional<std::string> error = validate_material_template(descriptor))
    {
        LOG_ERR("material_library: cannot register the material template '%s': %s",
                descriptor.name.c_str(),
                error->c_str());
        return nullptr;
    }
    if (descriptor.vertex_layouts.empty() && !descriptor.fullscreen)
    {
        LOG_ERR("material_library: cannot register the material template '%s': it names neither a vertex format "
                "nor a vertex layout",
                descriptor.name.c_str());
        return nullptr;
    }

    instance_factory create = descriptor.create_instance;
    if (!create)
    {
        create = make_instance<material>;
    }
    auto tmpl = std::make_shared<material_template>(*m_device, std::move(descriptor));
    try
    {
        tmpl->prewarm();
    }
    catch (const std::exception& error)
    {
        LOG_ERR("material_library: cannot register the material template '%s': %s", tmpl->name().c_str(), error.what());
        return nullptr;
    }
    add_template(tmpl, std::move(create));
    LOG_INF("material_library: registered the material template '%s'", tmpl->name().c_str());
    return tmpl;
}

std::shared_ptr<rendering_engine::material_template>
rendering_engine::material_library::register_graph(std::string_view graph_path)
{
    const std::string path = material_graph_path(graph_path);
    if (m_device == nullptr)
    {
        LOG_ERR("material_library: cannot register the material graph '%s' before the renderer is initialised",
                std::string{graph_path}.c_str());
        return nullptr;
    }
    if (path.empty())
    {
        LOG_ERR("material_library: cannot register the material graph '%s': it is not a path under shaders/",
                std::string{graph_path}.c_str());
        return nullptr;
    }
    for (const auto& [name, entry] : m_templates)
    {
        if (entry.graph == path)
        {
            return entry.tmpl;
        }
    }
    const std::string shader_path = assets::material_graph_shader_path(path);
    if (shader_path.empty())
    {
        LOG_ERR("material_library: cannot register the material graph '%s': its name does not end in %s",
                path.c_str(),
                std::string{assets::material_graph_extension}.c_str());
        return nullptr;
    }
    std::string text;
    std::string error;
    const std::string virtual_path = std::string{gpu::shader_library::asset_directory} + path;
    if (!core::default_vfs().read_text_file(virtual_path, text, &error))
    {
        LOG_ERR("material_library: cannot read the material graph '%s': %s", virtual_path.c_str(), error.c_str());
        return nullptr;
    }
    const std::optional<assets::material_graph_shader> shader = assets::generate_material_graph(text, path, error);
    if (!shader)
    {
        LOG_ERR("material_library: cannot register the material graph '%s': %s", path.c_str(), error.c_str());
        return nullptr;
    }

    std::shared_ptr<material_template> tmpl =
        register_template(graph_template(*shader, shader_path, m_scene_frame_layout));
    if (tmpl != nullptr)
    {
        registered_template& entry = m_templates.find(tmpl->name())->second;
        entry.graph = path;
        entry.generated = std::make_shared<assets::material_graph_shader>(*shader);
        entry.pending = std::make_shared<std::optional<assets::material_graph_shader>>();
    }
    return tmpl;
}

std::string rendering_engine::material_library::generate_graph_source(std::string_view graph_path,
                                                                      std::string_view text)
{
    const auto registered = std::find_if(m_templates.begin(),
                                         m_templates.end(),
                                         [graph_path](const auto& named) { return named.second.graph == graph_path; });
    if (registered == m_templates.end() || registered->second.generated == nullptr)
    {
        // Not registered yet: register_graph compiles the template's
        // shaders before it records the graph.
        return assets::material_graph_shader_source(graph_path, text);
    }
    return reload_material_graph_source(graph_path, text, *registered->second.generated, *registered->second.pending);
}

void rendering_engine::material_library::apply_graph_edits()
{
    for (auto& [name, entry] : m_templates)
    {
        if (entry.pending == nullptr || !entry.pending->has_value())
        {
            continue;
        }
        assets::material_graph_shader edit = std::move(**entry.pending);
        entry.pending->reset();
        const std::string shader_path = assets::material_graph_shader_path(entry.graph);
        material_template_descriptor descriptor = graph_template(edit, shader_path, m_scene_frame_layout);
        // The template keeps the name it was registered under.
        descriptor.name = name;
        // The shader library serves the edit's source from here on: the
        // generator serves what the template matches, and the text it
        // served before goes.
        const assets::material_graph_shader previous = *entry.generated;
        *entry.generated = std::move(edit);
        gpu::shader_library::refresh(shader_path);
        if (std::optional<std::string> refused = entry.tmpl->redeclare(std::move(descriptor)))
        {
            *entry.generated = previous;
            gpu::shader_library::refresh(shader_path);
            LOG_ERR("material_library: cannot register the material graph '%s' again: %s",
                    entry.graph.c_str(),
                    refused->c_str());
            continue;
        }
        for (material* instance : entry.tmpl->instances())
        {
            if (!entry.generated->light_function)
            {
                apply_graph_environment(*instance, m_environment);
            }
        }
        try
        {
            entry.tmpl->prewarm();
        }
        catch (const std::exception& compile_error)
        {
            LOG_ERR("material_library: the material graph '%s' does not compile: %s",
                    entry.graph.c_str(),
                    compile_error.what());
            continue;
        }
        LOG_INF("material_library: the material graph '%s' registered again with its edited declarations: %zu "
                "parameter(s), %zu texture slot(s), %zu instance(s) carried over",
                entry.graph.c_str(),
                entry.generated->parameters.size(),
                entry.generated->textures.size(),
                entry.tmpl->instances().size());
    }
}

void rendering_engine::material_library::apply_graph_environment(material& instance,
                                                                 const environment_probe* environment) const
{
    namespace names = assets::material_graph_environment;
    // x says whether an environment is bound; y, its intensity, is the
    // instance's own.
    core::math::vec4 switches = instance.parameter(names::parameter).value_or(core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f});
    switches.x = environment != nullptr ? 1.0f : 0.0f;
    (void)instance.set_vector(names::parameter, switches);
    if (environment != nullptr)
    {
        (void)instance.set_texture(names::irradiance, environment->irradiance());
        (void)instance.set_texture(names::prefiltered, environment->prefiltered());
    }
    else
    {
        (void)instance.clear_texture(names::irradiance);
        (void)instance.clear_texture(names::prefiltered);
    }
    // The shading tables hold the BRDF table and the rect lights' LTC
    // tables, so they are bound with or without an environment.
    if (m_shading_tables != nullptr)
    {
        (void)instance.set_texture(names::brdf_table, m_shading_tables->texture());
    }
}

std::shared_ptr<rendering_engine::material_template>
rendering_engine::material_library::find_template(std::string_view name) const
{
    const auto found = m_templates.find(name);
    return found != m_templates.end() ? found->second.tmpl : nullptr;
}

std::vector<std::string> rendering_engine::material_library::template_names() const
{
    std::vector<std::string> names;
    names.reserve(m_templates.size());
    for (const auto& [name, entry] : m_templates)
    {
        names.push_back(name);
    }
    return names;
}

std::unique_ptr<rendering_engine::material>
rendering_engine::material_library::create_material(std::string_view template_name)
{
    const auto found = m_templates.find(template_name);
    if (found == m_templates.end())
    {
        return nullptr;
    }
    std::unique_ptr<material> instance = found->second.create(found->second.tmpl);
    if (found->second.tmpl == m_standard_template && m_environment != nullptr)
    {
        static_cast<standard_material*>(instance.get())->set_environment(*m_environment);
    }
    if (found->second.environment)
    {
        apply_graph_environment(*instance, m_environment);
    }
    return instance;
}

std::shared_ptr<rendering_engine::material>
rendering_engine::material_library::create_shared_material(std::string_view template_name)
{
    return create_material(template_name);
}

rendering_engine::basic_material& rendering_engine::material_library::get_basic_material()
{
    return *m_basic_material;
}

rendering_engine::instanced_material& rendering_engine::material_library::get_instanced_material()
{
    return *m_instanced_material;
}

rendering_engine::phong_material& rendering_engine::material_library::get_phong_material()
{
    return *m_phong_material;
}

rendering_engine::standard_material& rendering_engine::material_library::get_standard_material()
{
    return *m_standard_material;
}

std::unique_ptr<rendering_engine::standard_material>
rendering_engine::material_library::create_standard_material(const environment_probe* environment)
{
    auto material = std::make_unique<standard_material>(m_standard_template);
    if (environment != nullptr)
    {
        material->set_environment(*environment);
    }
    return material;
}

const std::shared_ptr<rendering_engine::material_template>&
rendering_engine::material_library::get_standard_material_template() const
{
    return m_standard_template;
}

void rendering_engine::material_library::set_environment(const environment_probe* environment)
{
    // Mirror the choice onto every live standard material — the built-in
    // one and each instance create_standard_material handed out, whenever
    // it was made — so all their surfaces pick up the matching image-based
    // ambient. Every instance of the standard template is a
    // standard_material: that is the only type constructed over it.
    m_environment = environment;
    if (m_standard_template != nullptr)
    {
        // Copy the list: set_environment rebuilds the instance's bind group
        // but never registers or drops an instance, so this is only caution.
        const std::vector<material*> instances = m_standard_template->instances();
        for (material* instance : instances)
        {
            auto* standard = static_cast<standard_material*>(instance);
            if (environment != nullptr)
            {
                standard->set_environment(*environment);
            }
            else
            {
                standard->clear_environment();
            }
        }
    }
    // The instances of the templates that declare the environment's
    // parameter and slots (every material graph's) take it through them.
    for (const auto& [name, entry] : m_templates)
    {
        if (!entry.environment)
        {
            continue;
        }
        const std::vector<material*> instances = entry.tmpl->instances();
        for (material* instance : instances)
        {
            apply_graph_environment(*instance, environment);
        }
    }
}

void rendering_engine::material_library::refresh_texture_assets()
{
    // Every registered template's instances: the standard ones and those
    // of a game-defined template that bind texture assets.
    for (const auto& [name, entry] : m_templates)
    {
        for (material* instance : entry.tmpl->instances())
        {
            (void)instance->refresh_texture_assets();
        }
    }
}

rendering_engine::point_cloud_material& rendering_engine::material_library::get_point_cloud_material()
{
    return *m_point_cloud_material;
}

rendering_engine::line_material& rendering_engine::material_library::get_line_material()
{
    return *m_line_material;
}

rendering_engine::line_material& rendering_engine::material_library::get_debug_line_material()
{
    return *m_debug_line_material;
}

std::unique_ptr<rendering_engine::line_material>
rendering_engine::material_library::create_line_material(bool depth_tested)
{
    assert(m_line_template != nullptr && "material_library::create_line_material is only valid between init and quit");
    return std::make_unique<line_material>(m_line_template, depth_tested);
}

rendering_engine::grid_material& rendering_engine::material_library::get_grid_material()
{
    return *m_grid_material;
}

std::unique_ptr<rendering_engine::grid_material>
rendering_engine::material_library::create_grid_material(float fade_distance)
{
    // The fade distance is a define baked into the template's shaders, so
    // the new instance gets a template of its own, built on the device and
    // against the scene per-frame layout the built-in grid template uses.
    assert(m_grid_material != nullptr && "material_library::create_grid_material is only valid between init and quit");
    const material_template& builtin = m_grid_material->get_template();
    return std::make_unique<grid_material>(
        grid_material::create_template(builtin.device(), builtin.descriptor().frame_layout, fade_distance));
}

rendering_engine::ui_material& rendering_engine::material_library::get_ui_material()
{
    return *m_ui_material;
}

rendering_engine::ui_material& rendering_engine::material_library::get_ui_text_material()
{
    return *m_ui_text_material;
}
