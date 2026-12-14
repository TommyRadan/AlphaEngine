// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/hair_component.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>

#include <assets/asset_database.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/mesh_distance_field.hpp>
#include <assets/vertex.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/time.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;

        // The path a reference by path or GUID names.
        std::optional<std::string> resolve(const std::string& reference, const assets::asset_database* database)
        {
            if (const std::optional<core::guid> id = core::guid::parse(reference); id.has_value())
            {
                const assets::asset_record* record = database != nullptr ? database->find(*id) : nullptr;
                if (record == nullptr)
                {
                    return std::nullopt;
                }
                return record->path;
            }
            return reference;
        }

        // The model at @p path: its cooked form in cooked content, else imported.
        assets::gltf_document read_model(const std::string& path, const assets::asset_database* database)
        {
            if (const std::optional<std::string> cooked =
                    database != nullptr ? database->cooked_path_of(path) : std::nullopt)
            {
                std::vector<std::byte> bytes;
                std::string problem;
                if (!core::default_vfs().read_file(core::os::utf8_path(*cooked), bytes, &problem))
                {
                    throw std::runtime_error{"cannot read " + *cooked + ": " + problem};
                }
                return assets::read_cooked_model(
                    std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()},
                    core::os::utf8_path(path),
                    [](const std::string&) { return std::optional<assets::image>{}; });
            }
            return assets::import_gltf(core::os::utf8_path(path));
        }

        // The node of @p document named @p name (the first drawing what @p wanted asks for when empty).
        const assets::gltf_node* find_node(const assets::gltf_document& document,
                                           const std::string& name,
                                           bool (*wanted)(const assets::gltf_node&))
        {
            for (const assets::gltf_node& node : document.nodes)
            {
                if ((name.empty() || node.name == name) && wanted(node))
                {
                    return &node;
                }
            }
            return nullptr;
        }

        // Each guide's root skin over @p scalp, when it is skinned.
        std::vector<hair_strands::root_skin> skin_roots(const assets::strand_set& guides,
                                                        const assets::mesh_data& scalp)
        {
            std::vector<hair_strands::root_skin> skins;
            if (scalp.format != assets::vertex_format::position_uv_normal_tangent_skin ||
                guides.roots.size() != guides.count())
            {
                return skins;
            }
            const std::size_t vertex_count = scalp.vertex_bytes.size() / scalp.vertex_stride;
            skins.resize(guides.count());
            for (std::size_t g = 0; g < guides.count(); ++g)
            {
                const assets::strand_root& root = guides.roots[g];
                const std::size_t first = static_cast<std::size_t>(root.triangle) * 3;
                if (root.triangle == assets::no_strand_triangle || first + 3 > scalp.indices.size())
                {
                    continue;
                }
                const float bary[3]{root.barycentric.x, root.barycentric.y, root.barycentric.z};
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t index = scalp.indices[first + corner];
                    if (index >= vertex_count)
                    {
                        continue;
                    }
                    assets::vertex_position_uv_normal_tangent_skin vertex{};
                    std::memcpy(&vertex,
                                scalp.vertex_bytes.data() + static_cast<std::size_t>(index) * scalp.vertex_stride,
                                sizeof(vertex));
                    const float weights[4]{vertex.weights.x, vertex.weights.y, vertex.weights.z, vertex.weights.w};
                    for (std::size_t j = 0; j < 4; ++j)
                    {
                        skins[g].joints[corner * 4 + j] = vertex.joints[j];
                        skins[g].weights[corner * 4 + j] = weights[j] * bary[corner];
                    }
                }
            }
            return skins;
        }

        std::map<std::string, std::weak_ptr<const hair_strands>>& loaded_strands()
        {
            static std::map<std::string, std::weak_ptr<const hair_strands>> loaded;
            return loaded;
        }

        hair_strands read_strands(const std::string& model,
                                  const std::string& node,
                                  const std::string& groom,
                                  std::size_t guides,
                                  const assets::asset_database* database)
        {
            hair_strands made;
            if (!groom.empty())
            {
                const std::optional<std::string> path = resolve(groom, database);
                if (!path)
                {
                    throw std::runtime_error{"no asset has the GUID " + groom};
                }
                std::string text;
                std::string problem;
                if (!core::default_vfs().read_text_file(core::os::utf8_path(*path), text, &problem))
                {
                    throw std::runtime_error{"cannot read " + *path + ": " + problem};
                }
                const std::optional<assets::groom_description> description = assets::parse_groom(text, problem);
                if (!description)
                {
                    throw std::runtime_error{*path + " is not a groom: " + problem};
                }
                const std::optional<std::string> scalp_path = resolve(description->scalp_model, database);
                if (description->scalp_model.empty() || !scalp_path)
                {
                    throw std::runtime_error{*path + " names no scalp model"};
                }
                const assets::gltf_document document = read_model(*scalp_path, database);
                const assets::gltf_node* scalp =
                    find_node(document,
                              description->scalp_node,
                              [](const assets::gltf_node& candidate) { return !candidate.primitives.empty(); });
                if (scalp == nullptr)
                {
                    throw std::runtime_error{*scalp_path + " has no mesh to grow " + *path + " on"};
                }
                const assets::mesh_data& geometry = document.primitives[scalp->primitives.front()].geometry;
                std::vector<math::vec3> positions(geometry.vertex_bytes.size() / geometry.vertex_stride);
                for (std::size_t v = 0; v < positions.size(); ++v)
                {
                    std::memcpy(
                        &positions[v], geometry.vertex_bytes.data() + v * geometry.vertex_stride, sizeof(math::vec3));
                }
                // The full level alone: a cooked scalp carries its coarser levels after it.
                const std::span<const uint32_t> full_level =
                    std::span<const uint32_t>(geometry.indices).first(assets::full_level_index_count(geometry));
                made.strands = assets::grow_groom(*description, positions, full_level);
                made.root_skins = skin_roots(made.strands.guides, geometry);
                return made;
            }

            const std::optional<std::string> path = resolve(model, database);
            if (model.empty() || !path)
            {
                throw std::runtime_error{"no model is named"};
            }
            const assets::gltf_document document = read_model(*path, database);
            const assets::gltf_node* found =
                find_node(document,
                          node,
                          [](const assets::gltf_node& candidate) { return candidate.strands != assets::gltf_npos; });
            if (found == nullptr)
            {
                throw std::runtime_error{*path + " has no strands" + (node.empty() ? "" : " at its node " + node)};
            }
            const assets::gltf_strands& source = document.strands[found->strands];
            made.strands = assets::make_strand_asset(source.strands, guides);
            if (source.scalp != assets::gltf_npos && source.scalp < document.primitives.size())
            {
                made.root_skins = skin_roots(made.strands.guides, document.primitives[source.scalp].geometry);
            }
            return made;
        }
    } // namespace

    std::shared_ptr<const hair_strands> load_hair_strands(const std::string& model,
                                                          const std::string& node,
                                                          const std::string& groom,
                                                          std::size_t guides,
                                                          const assets::asset_database* database,
                                                          std::string* error)
    {
        const std::string key = model + '\n' + node + '\n' + groom + '\n' + std::to_string(guides);
        auto& loaded = loaded_strands();
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        if (const auto found = loaded.find(key); found != loaded.end())
        {
            if (std::shared_ptr<const hair_strands> held = found->second.lock())
            {
                return held;
            }
        }
        try
        {
            auto made = std::make_shared<const hair_strands>(read_strands(model, node, groom, guides, database));
            if (made->strands.guides.count() == 0)
            {
                throw std::runtime_error{"it grows no strand"};
            }
            loaded[key] = made;
            return made;
        }
        catch (const std::exception& problem)
        {
            if (error != nullptr)
            {
                *error = problem.what();
            }
            return nullptr;
        }
    }

    void hair_component::set_strands(std::shared_ptr<const hair_strands> strands)
    {
        m_strands = std::move(strands);
        m_strands_given = m_strands != nullptr;
        m_loaded_key.clear();
        ++m_reset_serial;
    }

    void hair_component::load(const node& owner)
    {
        if (m_strands_given)
        {
            return;
        }
        const std::string key = model + '\n' + strands_node + '\n' + groom + '\n' + std::to_string(guides);
        if (key == m_loaded_key)
        {
            return;
        }
        m_loaded_key = key;
        m_strands.reset();
        ++m_reset_serial;
        if (model.empty() && groom.empty())
        {
            return;
        }
        const engine_services* services = services_of(owner);
        std::string error;
        m_strands = load_hair_strands(
            model, strands_node, groom, guides, services != nullptr ? services->asset_database : nullptr, &error);
        if (m_strands == nullptr)
        {
            LOG_WRN("hair: %s", error.c_str());
        }
    }

    void hair_component::on_attach(node& owner)
    {
        runtime::scene* scene = owner.scene();
        rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::hair_component::on_attach: node has no scene render_world; the hair has no proxy");
            return;
        }
        load(owner);
        rendering_engine::hair_proxy proxy{};
        proxy.active = owner.is_effective_active();
        proxy.enabled = enabled;
        proxy.reset_serial = m_reset_serial;
        m_world = world;
        m_proxy = world->create_hair(proxy);
    }

    void hair_component::on_destroy()
    {
        if (m_world != nullptr)
        {
            m_world->destroy_hair(m_proxy);
        }
        m_world = nullptr;
        m_proxy = {};
    }

    void hair_component::on_update(node& owner)
    {
        if (!m_playing || !enabled)
        {
            return;
        }
        const engine_services* services = services_of(owner);
        if (services == nullptr || services->time == nullptr)
        {
            return;
        }
        m_pending += std::max(services->time->delta_time(), 0.0);
    }

    void hair_component::on_active_changed(node& owner, bool active)
    {
        (void)owner;
        if (m_world == nullptr)
        {
            return;
        }
        if (rendering_engine::hair_proxy* proxy = m_world->hair(m_proxy))
        {
            proxy->active = active;
        }
    }

    void hair_component::extract(node& owner)
    {
        if (m_world == nullptr)
        {
            return;
        }
        rendering_engine::hair_proxy* proxy = m_world->hair(m_proxy);
        if (proxy == nullptr)
        {
            return;
        }
        load(owner);
        proxy->enabled = enabled;
        // The proxy shares the strands the component holds.
        proxy->strands = m_strands != nullptr
                             ? std::shared_ptr<const assets::strand_asset>(m_strands, &m_strands->strands)
                             : nullptr;
        if (proxy->reset_serial != m_reset_serial)
        {
            proxy->reset_serial = m_reset_serial;
            m_steps_run = 0;
        }

        rendering_engine::hair_appearance& appearance = proxy->appearance;
        appearance.shading.color = color;
        appearance.shading.roughness = std::clamp(roughness, rendering_engine::hair_min_roughness, 1.0f);
        appearance.width_scale = std::max(width_scale, 0.0f);
        appearance.card_error = std::max(card_error, 0.0f);
        appearance.casts_shadows = casts_shadows;

        rendering_engine::hair_simulation_settings& simulation = proxy->simulation;
        simulation.gravity = gravity;
        simulation.wind = wind;
        simulation.damping = damping;
        simulation.root_stiffness = root_stiffness;
        simulation.tip_stiffness = tip_stiffness;
        simulation.time_step = std::max(time_step, 1e-4f);

        // The whole steps the game time adds up to, up to a frame's worth;
        // a whole step's worth less a hair still counts, as for a fluid.
        const double step = static_cast<double>(simulation.time_step);
        const double whole = std::floor(m_pending / step + 1e-6);
        const auto steps =
            static_cast<std::uint32_t>(std::min(whole, double{rendering_engine::max_hair_steps_per_frame}));
        m_pending =
            whole > static_cast<double>(steps) ? 0.0 : std::max(m_pending - static_cast<double>(steps) * step, 0.0);
        proxy->steps = steps;
        m_steps_run += steps;

        // The colliders in render space, each through the node it names.
        const math::mat4 placed = render_matrix(owner, *m_world);

        // A node that jumped further than a strand could swing in a frame
        // (a teleport, a respawn) puts its hair back at rest where it landed.
        const math::vec3 at{placed.m[12], placed.m[13], placed.m[14]};
        if (m_placed && teleport_distance > 0.0f && math::distance(at, m_last_position) > teleport_distance &&
            proxy->origin_serial == m_origin_serial)
        {
            ++m_reset_serial;
            proxy->reset_serial = m_reset_serial;
            m_steps_run = 0;
        }
        m_last_position = at;
        m_origin_serial = proxy->origin_serial;
        m_placed = true;
        runtime::scene* scene = owner.scene();
        simulation.capsule_count = 0;
        for (std::uint32_t c = 0; c < std::min<std::uint32_t>(collider_count, rendering_engine::max_hair_capsules); ++c)
        {
            const hair_collider& collider = colliders[c];
            math::mat4 space = placed;
            if (!collider.node.empty() && scene != nullptr)
            {
                if (const node* named = scene->find(core::string_id{collider.node}))
                {
                    space = render_matrix(*named, *m_world);
                }
            }
            rendering_engine::hair_capsule& capsule = simulation.capsules[simulation.capsule_count++];
            capsule.a = rendering_engine::hair_frame_point(space, collider.a);
            capsule.b = rendering_engine::hair_frame_point(space, collider.b);
            // A capsule scales with its node's longest axis.
            const float scale = std::max({math::length(math::vec3{space.m[0], space.m[1], space.m[2]}),
                                          math::length(math::vec3{space.m[4], space.m[5], space.m[6]}),
                                          math::length(math::vec3{space.m[8], space.m[9], space.m[10]})});
            capsule.radius = collider.radius * scale;
        }

        // Each guide's frame: the node, times its root's skinning where the
        // node's mesh is skinned by a palette.
        const std::size_t guide_count = m_strands != nullptr ? m_strands->strands.guides.count() : 0;
        proxy->frames.assign(guide_count, placed);
        if (guide_count == 0 || m_strands->root_skins.size() != guide_count)
        {
            return;
        }
        const mesh_component* mesh = owner.get_component<mesh_component>();
        const std::span<const math::mat4> palette =
            mesh != nullptr ? mesh->joint_matrices() : std::span<const math::mat4>{};
        if (palette.empty())
        {
            return;
        }
        for (std::size_t g = 0; g < guide_count; ++g)
        {
            const hair_strands::root_skin& skin = m_strands->root_skins[g];
            math::mat4 skinned{0.0f};
            float total = 0.0f;
            for (std::size_t i = 0; i < skin.joints.size(); ++i)
            {
                if (skin.weights[i] == 0.0f || skin.joints[i] >= palette.size())
                {
                    continue;
                }
                for (std::size_t e = 0; e < 16; ++e)
                {
                    skinned.m[e] += palette[skin.joints[i]].m[e] * skin.weights[i];
                }
                total += skin.weights[i];
            }
            if (total > 0.0f)
            {
                for (float& e : skinned.m)
                {
                    e /= total;
                }
                proxy->frames[g] = placed * skinned;
            }
        }
    }
} // namespace runtime
