// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/foliage_component.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>

#include <alpha/config.hpp>
#if ALPHA_WITH_PHYSICS
#include <map>

#include <core/math/ray.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#endif

static_assert(assets::foliage_layer_max_levels == rendering_engine::foliage_max_levels,
              "a layer's type has as many levels of detail as the renderer draws");

namespace
{
    namespace names = rendering_engine::foliage_material_names;

    // The VFS path of the file @p reference names, a GUID (looked up in
    // @p services' asset database) or a VFS path; false with @p error
    // saying why when it names none.
    bool path_of(const std::string& reference,
                 const runtime::engine_services* services,
                 std::string& path,
                 std::string& error)
    {
        path = reference;
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const assets::asset_database* database = services != nullptr ? services->asset_database : nullptr;
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                error = database == nullptr ? "no asset database to look the GUID up in"
                                            : "the asset database has no asset of that GUID";
                return false;
            }
            path = *found;
        }
        return true;
    }

    // Reads the file @p reference names (@ref path_of) into @p bytes; false
    // with @p error saying why when it cannot.
    bool read_reference(const std::string& reference,
                        const runtime::engine_services* services,
                        std::vector<std::byte>& bytes,
                        std::string& error)
    {
        std::string path;
        return path_of(reference, services, path, error) &&
               core::default_vfs().read_file(core::os::utf8_path(path), bytes, &error);
    }

    // The point the levels are picked from: the active camera's eye, or,
    // with no camera, a point high above the layer, which draws nothing.
    core::math::vec3 viewer_of(const rendering_engine::render_world& world, const core::math::mat4& layer_world)
    {
        if (const rendering_engine::camera_proxy* camera = world.camera(world.active_camera()))
        {
            const float* m = camera->world.data();
            return core::math::vec3{m[12], m[13], m[14]};
        }
        const core::math::vec4 above = layer_world * core::math::vec4{0.0f, 0.0f, 1.0e6f, 1.0f};
        return core::math::vec3{above.x, above.y, above.z};
    }

    // The maps revision of the terrain on @p owner the plants stand on, or 0
    // with none.
    uint64_t terrain_revision(runtime::node& owner)
    {
        const runtime::terrain_component* terrain = owner.get_component<runtime::terrain_component>();
        return terrain != nullptr && terrain->heightmap().valid() ? terrain->maps_revision() : 0;
    }
} // namespace

runtime::foliage_component::foliage_component() : m_instances{std::make_shared<std::vector<assets::foliage_instance>>()}
{
}

runtime::foliage_component::~foliage_component()
{
    release_colliders();
}

runtime::foliage_component::foliage_component(foliage_component&&) noexcept = default;

runtime::foliage_component& runtime::foliage_component::operator=(foliage_component&&) noexcept = default;

runtime::foliage_component runtime::foliage_component::clone() const
{
    foliage_component copy;
    copy.wind = wind;
    copy.set_layer(m_layer, m_layer_reference);
    // Scattered plants are scattered again where the copy stands.
    if (!m_scattered)
    {
        copy.set_instances(*m_instances, m_instances_reference);
    }
    return copy;
}

void runtime::foliage_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    if (m_world == nullptr)
    {
        LOG_WRN("runtime::foliage_component::on_attach: node has no scene render_world; the plants are not drawn");
    }
    m_active = owner.is_effective_active();
    if (m_world != nullptr)
    {
        m_renderer.set_visible(*m_world, m_active);
    }
#if ALPHA_WITH_PHYSICS
    const engine_services* services = services_of(owner);
    if (services != nullptr && services->physics != nullptr)
    {
        if (m_colliders == nullptr)
        {
            m_colliders = std::make_unique<physics::instance_collider_state>();
        }
        m_colliders->active = m_active;
        services->physics->attach(owner, *m_colliders);
        m_colliders_due = true;
    }
#endif
}

void runtime::foliage_component::release_colliders()
{
#if ALPHA_WITH_PHYSICS
    if (m_colliders != nullptr && m_colliders->attached != nullptr)
    {
        m_colliders->attached->detach(*m_colliders);
    }
#endif
}

void runtime::foliage_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_renderer.clear(*m_world);
    }
    m_world = nullptr;
    release_colliders();
}

void runtime::foliage_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    m_active = active;
    if (m_world != nullptr)
    {
        m_renderer.set_visible(*m_world, active);
    }
#if ALPHA_WITH_PHYSICS
    if (m_colliders != nullptr)
    {
        m_colliders->active = active;
    }
#endif
}

bool runtime::foliage_component::set_layer(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        set_layer(assets::foliage_layer{});
        return true;
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!read_reference(reference, services, bytes, error))
    {
        LOG_WRN("runtime::foliage_component: the layer '%s' could not be read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, &error);
    if (!layer.has_value())
    {
        LOG_WRN("runtime::foliage_component: the layer '%s' is not one (%s)", reference.c_str(), error.c_str());
        return false;
    }
    set_layer(std::move(*layer), reference);
    return true;
}

void runtime::foliage_component::set_layer(assets::foliage_layer layer, std::string reference)
{
    m_layer = std::move(layer);
    m_layer_reference = m_layer.types.empty() ? std::string{} : std::move(reference);
    m_resources_due = true;
    m_resources_failed = false;
    m_instances_due = true;
    m_colliders_due = true;
    m_scatter_due = m_scattered;
}

bool runtime::foliage_component::set_instances(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        m_instances = std::make_shared<std::vector<assets::foliage_instance>>();
        m_instances_reference.clear();
        m_scattered = true;
        m_scatter_due = true;
        m_instances_due = true;
        m_colliders_due = true;
        return true;
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!read_reference(reference, services, bytes, error))
    {
        LOG_WRN("runtime::foliage_component: the plants '%s' could not be read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    std::optional<std::vector<assets::foliage_instance>> plants = assets::decode_foliage(bytes, error);
    if (!plants.has_value())
    {
        LOG_WRN("runtime::foliage_component: the plants '%s' do not read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    set_instances(std::move(*plants), reference);
    return true;
}

void runtime::foliage_component::set_instances(std::vector<assets::foliage_instance> instances, std::string reference)
{
    m_instances = std::make_shared<std::vector<assets::foliage_instance>>(std::move(instances));
    m_instances_reference = std::move(reference);
    m_scattered = false;
    m_scatter_due = false;
    m_instances_due = true;
    m_colliders_due = true;
}

const std::vector<assets::foliage_instance>& runtime::foliage_component::instances() const noexcept
{
    return *m_instances;
}

std::size_t runtime::foliage_component::scatter(node& owner)
{
    const std::vector<assets::foliage_scatter_rule> rules = m_layer.scatter_rules();
    std::vector<assets::foliage_instance> plants;
    const terrain_component* terrain = owner.get_component<terrain_component>();
    if (terrain != nullptr && terrain->heightmap().valid())
    {
        const assets::terrain_heightfield field = terrain->heightfield();
        const assets::image& splat = terrain->splat_map();
        const float half = 0.5f * terrain->size;
        assets::foliage_area area{core::math::vec2{-half, -half}, core::math::vec2{half, half}};
        if (m_layer.area.has_value())
        {
            area.min =
                core::math::vec2{std::max(area.min.x, m_layer.area->min.x), std::max(area.min.y, m_layer.area->min.y)};
            area.max =
                core::math::vec2{std::min(area.max.x, m_layer.area->max.x), std::min(area.max.y, m_layer.area->max.y)};
        }
        plants = assets::scatter_foliage(
            assets::terrain_foliage_surface(field, splat.get_pixels() != nullptr ? &splat : nullptr), rules, area);
        m_scattered_revision = terrain->maps_revision();
    }
    else if (m_layer.area.has_value())
    {
        const assets::foliage_surface level = [](float, float, assets::foliage_ground& ground)
        {
            ground.height = 0.0f;
            return true;
        };
        plants = assets::scatter_foliage(level, rules, *m_layer.area);
        m_scattered_revision = 0;
    }
    m_instances = std::make_shared<std::vector<assets::foliage_instance>>(std::move(plants));
    m_instances_reference.clear();
    m_scattered = true;
    m_scatter_due = false;
    m_instances_due = true;
    m_colliders_due = true;
    return m_instances->size();
}

std::size_t runtime::foliage_component::paint(node& owner, const core::math::vec2& centre, float radius, uint32_t type)
{
    if (type >= m_layer.types.size() || !(radius > 0.0f))
    {
        return 0;
    }
    assets::foliage_scatter_rule rule = m_layer.types[type].scatter.value_or(assets::foliage_scatter_rule{});
    rule.type = type;
    if (!m_layer.types[type].scatter.has_value())
    {
        rule.density = 1.0f;
    }

    // The ground under the disc: the terrain on the node, else the
    // colliders straight below in the world, else level ground.
    assets::foliage_surface surface;
    const terrain_component* terrain = owner.get_component<terrain_component>();
    std::optional<assets::terrain_heightfield> field;
    if (terrain != nullptr && terrain->heightmap().valid())
    {
        field = terrain->heightfield();
        const assets::image& splat = terrain->splat_map();
        surface = assets::terrain_foliage_surface(*field, splat.get_pixels() != nullptr ? &splat : nullptr);
    }
#if ALPHA_WITH_PHYSICS
    else if (const engine_services* services = services_of(owner); services != nullptr && services->physics != nullptr)
    {
        const physics::world* world = services->physics;
        const core::math::mat4 to_world = owner.world_matrix();
        const core::math::mat4 to_local = core::math::inverse(to_world);
        const runtime::node* self = &owner;
        surface = [world, to_world, to_local, self](float x, float y, assets::foliage_ground& ground)
        {
            const core::math::vec4 point = to_world * core::math::vec4{x, y, 0.0f, 1.0f};
            constexpr float reach = 10000.0f;
            const std::optional<physics::raycast_hit> hit =
                world->raycast(core::math::ray{core::math::vec3{point.x, point.y, point.z + reach},
                                               core::math::vec3{0.0f, 0.0f, -1.0f}},
                               2.0f * reach,
                               false,
                               physics::world::all_layers,
                               std::span<const runtime::node* const>{&self, 1});
            if (!hit.has_value())
            {
                return false;
            }
            const core::math::vec4 local = to_local * core::math::vec4{hit->point.x, hit->point.y, hit->point.z, 1.0f};
            const core::math::vec4 normal =
                to_local * core::math::vec4{hit->normal.x, hit->normal.y, hit->normal.z, 0.0f};
            ground.height = local.z;
            ground.normal = core::math::normalize(core::math::vec3{normal.x, normal.y, normal.z});
            return true;
        };
    }
#endif
    else
    {
        surface = [](float, float, assets::foliage_ground& ground)
        {
            ground.height = 0.0f;
            return true;
        };
    }

    const assets::foliage_area square{core::math::vec2{centre.x - radius, centre.y - radius},
                                      core::math::vec2{centre.x + radius, centre.y + radius}};
    std::vector<assets::foliage_instance> placed = assets::scatter_foliage(surface, std::span{&rule, 1}, square);
    std::erase_if(placed,
                  [&](const assets::foliage_instance& plant)
                  {
                      const float dx = plant.position.x - centre.x;
                      const float dy = plant.position.y - centre.y;
                      return dx * dx + dy * dy > radius * radius;
                  });

    // The plants change from here on: a copy, which the renderer's view of
    // the old ones does not see until the next extraction hands it over.
    auto plants = std::make_shared<std::vector<assets::foliage_instance>>(*m_instances);
    (void)assets::erase_foliage(*plants, centre, radius, type);
    plants->insert(plants->end(), placed.begin(), placed.end());
    m_instances = std::move(plants);
    m_scattered = false;
    m_scatter_due = false;
    m_instances_due = true;
    m_colliders_due = true;
    return placed.size();
}

std::size_t
runtime::foliage_component::erase(const core::math::vec2& centre, float radius, std::optional<uint32_t> type)
{
    auto plants = std::make_shared<std::vector<assets::foliage_instance>>(*m_instances);
    const std::size_t removed = assets::erase_foliage(*plants, centre, radius, type);
    if (removed == 0)
    {
        return 0;
    }
    m_instances = std::move(plants);
    m_scattered = false;
    m_scatter_due = false;
    m_instances_due = true;
    m_colliders_due = true;
    return removed;
}

bool runtime::foliage_component::save(const engine_services* services, std::string* error)
{
    const auto fail = [error](const std::string& reason)
    {
        LOG_WRN("runtime::foliage_component::save: %s", reason.c_str());
        if (error != nullptr)
        {
            *error = reason;
        }
        return false;
    };
    if (m_instances_reference.empty())
    {
        return fail("the plants have no file to be written to");
    }
    std::string path;
    std::string reason;
    if (!path_of(m_instances_reference, services, path, reason))
    {
        return fail("the plants' file '" + m_instances_reference + "' has no path: " + reason);
    }
    const std::vector<std::byte> bytes = assets::encode_foliage(*m_instances);
    if (!core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &reason))
    {
        return fail("the plants could not be written to '" + path + "': " + reason);
    }
    return true;
}

rendering_engine::material* runtime::foliage_component::material(std::size_t type, std::size_t level) const noexcept
{
    if (type >= m_types.size() || type >= m_layer.types.size() || level >= m_layer.types[type].levels.size())
    {
        return nullptr;
    }
    const type_resources& resources = m_types[type];
    return resources.level_materials[level] != nullptr ? resources.level_materials[level].get()
                                                       : resources.material.get();
}

bool runtime::foliage_component::prepare(const engine_services& services)
{
    if (!m_resources_due)
    {
        return !m_resources_failed;
    }
    m_resources_due = false;
    m_resources_failed = true;
    // The draws name the materials about to go.
    m_renderer.clear(*m_world);
    m_types.clear();
    m_draws.clear();
    m_instances_due = true;
    if (m_layer.types.empty())
    {
        return false;
    }
    const std::shared_ptr<rendering_engine::material_template> tmpl =
        rendering_engine::foliage_material_template(services.renderer->materials());
    if (tmpl == nullptr)
    {
        LOG_ERR("runtime::foliage_component: the foliage material template could not be registered");
        return false;
    }

    m_types.resize(m_layer.types.size());
    m_draws.resize(m_layer.types.size());
    for (std::size_t index = 0; index < m_layer.types.size(); ++index)
    {
        const assets::foliage_layer_type& type = m_layer.types[index];
        type_resources& resources = m_types[index];
        rendering_engine::foliage_type_draw& draw = m_draws[index];

        // A material drawing @p albedo, the type's or a level's own, its
        // cards turned to the camera with @p billboard.
        const auto make_material = [&](const std::string& albedo, bool billboard)
        {
            std::unique_ptr<rendering_engine::material> made = rendering_engine::make_foliage_material(tmpl, billboard);
            if (!albedo.empty())
            {
                try
                {
                    std::shared_ptr<rendering_engine::texture_asset> texture =
                        services.assets->load_texture(core::os::utf8_path(albedo), assets::color_space::srgb);
                    (void)made->set_texture(names::albedo_map, texture);
                    resources.albedos.push_back(std::move(texture));
                }
                catch (const std::exception& error)
                {
                    LOG_WRN("runtime::foliage_component: the albedo '%s' of type '%s' did not load (%s)",
                            albedo.c_str(),
                            type.name.c_str(),
                            error.what());
                }
            }
            (void)made->set_vector(names::color, type.color);
            (void)made->set_vector(names::foliage,
                                   core::math::vec4{type.height, type.flutter, type.alpha_cutoff, type.roughness});
            rendering_engine::set_foliage_wind(*made, wind);
            return made;
        };

        resources.material = make_material(type.albedo, false);
        for (std::size_t level = 0; level < type.levels.size(); ++level)
        {
            const assets::foliage_layer_level& described = type.levels[level];
            rendering_engine::material* drawn_with = resources.material.get();
            if (described.billboard || !described.albedo.empty())
            {
                resources.level_materials[level] =
                    make_material(described.albedo.empty() ? type.albedo : described.albedo, described.billboard);
                drawn_with = resources.level_materials[level].get();
            }
            resources.meshes[level] = runtime::resolve_mesh_reference(*services.assets, described.mesh);
            draw.levels[level] = rendering_engine::foliage_level_draw{
                resources.meshes[level], described.lod, drawn_with, described.billboard};
            if (level > 0)
            {
                draw.distances.switch_distance[level - 1] = described.distance;
            }
        }
        draw.distances.levels = static_cast<uint32_t>(type.levels.size());
        draw.distances.cull_distance = type.cull_distance;
        draw.distances.hysteresis = type.hysteresis;
        draw.casts_shadow = type.casts_shadow;
        draw.tint_variation = type.tint_variation;
    }
    m_applied_wind.reset();
    m_resources_failed = false;
    return true;
}

void runtime::foliage_component::extract(node& owner)
{
    if (m_scattered && (m_scatter_due || terrain_revision(owner) != m_scattered_revision))
    {
        scatter(owner);
    }
#if ALPHA_WITH_PHYSICS
    update_colliders(owner);
#endif
    if (m_world == nullptr)
    {
        return;
    }
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->gpu == nullptr || services->renderer == nullptr || services->assets == nullptr)
    {
        return;
    }
    if (!prepare(*services))
    {
        return;
    }

    if (m_instances_due)
    {
        m_instances_due = false;
        // A type's cells are bounded by its nearest level's geometry.
        std::vector<core::math::aabb> bounds;
        bounds.reserve(m_types.size());
        for (const type_resources& type : m_types)
        {
            const rendering_engine::mesh_asset* mesh = type.meshes[0].get();
            bounds.push_back(mesh != nullptr ? mesh->bounds : core::math::aabb{});
        }
        m_renderer.set_instances(*m_world, m_instances, bounds, m_layer.cell_size);
    }

    if (!m_applied_wind.has_value() || m_applied_wind->direction.x != wind.direction.x ||
        m_applied_wind->direction.y != wind.direction.y || m_applied_wind->strength != wind.strength ||
        m_applied_wind->frequency != wind.frequency)
    {
        for (type_resources& type : m_types)
        {
            rendering_engine::set_foliage_wind(*type.material, wind);
            for (const std::unique_ptr<rendering_engine::material>& level : type.level_materials)
            {
                if (level != nullptr)
                {
                    rendering_engine::set_foliage_wind(*level, wind);
                }
            }
        }
        m_applied_wind = wind;
    }

    const core::math::mat4 world = render_matrix(owner, *m_world);
    m_renderer.update(*m_world, viewer_of(*m_world, world), world, m_draws, rendering_engine::layer_default);
}

#if ALPHA_WITH_PHYSICS
void runtime::foliage_component::update_colliders(node& owner)
{
    if (m_colliders == nullptr || m_colliders->attached == nullptr)
    {
        return;
    }
    const core::math::mat4 world = owner.world_matrix();
    if (!m_colliders_due && std::equal(world.data(), world.data() + 16, m_collider_world.data()))
    {
        return;
    }
    m_colliders_due = false;
    m_collider_world = world;

    // A plant's capsule stands upright in the world, where the node places
    // its foot, scaled by the node's scale (taken as uniform, along its up)
    // and by its own. The capsules of a cell of the layer's grid are one
    // body, so each body's bounds stay small; the groups follow the order
    // of the plants, so the bodies are made in the same order on every run.
    const float* m = world.data();
    const float node_scale = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
    const float cell = m_layer.cell_size > 0.0f ? m_layer.cell_size : 32.0f;
    std::map<std::pair<int64_t, int64_t>, std::size_t> group_of;
    physics::instance_collider_state& state = *m_colliders;
    state.groups.clear();
    state.layer = m_layer.collision_layer;
    for (const assets::foliage_instance& plant : *m_instances)
    {
        if (plant.type >= m_layer.types.size() || !m_layer.types[plant.type].collision.has_value())
        {
            continue;
        }
        const assets::foliage_collision& collision = *m_layer.types[plant.type].collision;
        const std::pair<int64_t, int64_t> key{static_cast<int64_t>(std::floor(plant.position.x / cell)),
                                              static_cast<int64_t>(std::floor(plant.position.y / cell))};
        const auto [found, added] = group_of.try_emplace(key, state.groups.size());
        if (added)
        {
            state.groups.emplace_back();
        }
        const core::math::vec4 foot =
            world * core::math::vec4{plant.position.x, plant.position.y, plant.position.z, 1.0f};
        physics::instance_capsule capsule;
        capsule.base = core::math::vec3{foot.x, foot.y, foot.z};
        capsule.radius = collision.radius * plant.scale * node_scale;
        capsule.height = collision.height * plant.scale * node_scale;
        state.groups[found->second].push_back(capsule);
    }
    ++state.revision;
}
#endif
