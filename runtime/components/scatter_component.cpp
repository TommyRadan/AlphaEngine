// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/scatter_component.hpp>

#include <algorithm>
#include <exception>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/vertex.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/instanced_mesh.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // The cells along each side of a chunk: what an edit places again at
    // the least.
    constexpr uint32_t chunk_cells = assets::scatter_chunk_cells;

    // The file @p reference names, a GUID looked up in @p services' asset
    // database or a VFS path, read into @p bytes; false with @p error saying
    // why when it cannot be.
    bool read_reference(const std::string& reference,
                        const runtime::engine_services* services,
                        std::vector<std::byte>& bytes,
                        std::string& error)
    {
        std::string path = reference;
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
        return core::default_vfs().read_file(core::os::utf8_path(path), bytes, &error);
    }

    // The terrain on @p owner or on the nearest node above it, with the node it is on.
    runtime::terrain_component* find_terrain(const runtime::node& owner, const runtime::node*& terrain_node)
    {
        for (auto* at = const_cast<runtime::node*>(&owner); at != nullptr; at = at->parent())
        {
            if (auto* terrain = at->get_component<runtime::terrain_component>())
            {
                terrain_node = at;
                return terrain;
            }
        }
        terrain_node = nullptr;
        return nullptr;
    }
} // namespace

runtime::scatter_component::scatter_component() = default;
runtime::scatter_component::~scatter_component() = default;
runtime::scatter_component::scatter_component(scatter_component&&) noexcept = default;
runtime::scatter_component& runtime::scatter_component::operator=(scatter_component&&) noexcept = default;

runtime::scatter_component runtime::scatter_component::clone() const
{
    scatter_component copy;
    copy.rule = rule;
    copy.max_instances = max_instances;
    copy.m_mesh = m_mesh;
    copy.m_material = m_material;
    copy.m_mask = m_mask;
    copy.m_mask_reference = m_mask_reference;
    copy.m_baked = m_baked;
    copy.m_baked_reference = m_baked_reference;
    return copy;
}

void runtime::scatter_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    m_active = owner.is_effective_active();
}

void runtime::scatter_component::on_destroy()
{
    destroy_proxy();
    m_source.reset();
    m_world = nullptr;
}

void runtime::scatter_component::on_active_changed(node& /*owner*/, bool active)
{
    m_active = active;
    if (!active)
    {
        destroy_proxy();
    }
}

void runtime::scatter_component::set_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh)
{
    destroy_proxy();
    m_source.reset();
    m_mesh = std::move(mesh);
}

void runtime::scatter_component::set_material(std::shared_ptr<rendering_engine::material> material)
{
    destroy_proxy();
    m_source.reset();
    m_material = std::move(material);
    m_material_failed = false;
}

bool runtime::scatter_component::set_mask(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        set_mask(assets::image{});
        return true;
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!read_reference(reference, services, bytes, error))
    {
        LOG_WRN("runtime::scatter_component: the mask '%s' could not be read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    try
    {
        set_mask(assets::image{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}, reference);
        return true;
    }
    catch (const std::exception& decode_error)
    {
        LOG_WRN(
            "runtime::scatter_component: the mask '%s' is not an image (%s)", reference.c_str(), decode_error.what());
        return false;
    }
}

void runtime::scatter_component::set_mask(assets::image mask, std::string reference)
{
    m_mask = std::move(mask);
    m_mask_reference = m_mask.get_pixels() != nullptr ? std::move(reference) : std::string{};
    m_full_pending = true;
}

bool runtime::scatter_component::set_baked(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        m_baked.reset();
        m_baked_reference.clear();
        m_full_pending = true;
        return true;
    }
    std::vector<std::byte> bytes;
    std::string error;
    if (!read_reference(reference, services, bytes, error))
    {
        LOG_WRN("runtime::scatter_component: the baked placements '%s' could not be read (%s)",
                reference.c_str(),
                error.c_str());
        return false;
    }
    std::optional<std::vector<assets::scatter_placement>> placements = assets::decode_scatter_placements(bytes, error);
    if (!placements.has_value())
    {
        LOG_WRN("runtime::scatter_component: the baked placements '%s' could not be read (%s)",
                reference.c_str(),
                error.c_str());
        return false;
    }
    m_baked = std::move(*placements);
    m_baked_reference = reference;
    m_full_pending = true;
    return true;
}

bool runtime::scatter_component::bake(const std::string& path, std::string* error)
{
    std::vector<assets::scatter_placement> drawn = placements();
    const std::vector<std::byte> bytes = assets::encode_scatter_placements(drawn);
    std::string reason;
    if (path.empty() || !core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &reason))
    {
        reason = path.empty() ? "no file was named" : reason;
        LOG_WRN("runtime::scatter_component::bake: the placements could not be written to '%s': %s",
                path.c_str(),
                reason.c_str());
        if (error != nullptr)
        {
            *error = reason;
        }
        return false;
    }
    m_baked = std::move(drawn);
    m_baked_reference = path;
    m_full_pending = true;
    return true;
}

std::vector<assets::scatter_placement> runtime::scatter_component::placements() const
{
    if (m_baked.has_value())
    {
        const std::size_t count = std::min<std::size_t>(m_baked->size(), max_instances);
        return {m_baked->begin(), m_baked->begin() + static_cast<std::ptrdiff_t>(count)};
    }
    std::vector<assets::scatter_placement> all;
    for (const chunk& piece : m_chunks)
    {
        for (const assets::scatter_placement& placement : piece.placements)
        {
            if (all.size() >= max_instances)
            {
                return all;
            }
            all.push_back(placement);
        }
    }
    return all;
}

void runtime::scatter_component::evaluate_all(const assets::scatter_surface& surface)
{
    m_cells_per_side = assets::scatter_grid_size(rule, surface.field);
    m_chunks_per_side = (m_cells_per_side + chunk_cells - 1u) / chunk_cells;
    m_chunks.assign(static_cast<std::size_t>(m_chunks_per_side) * m_chunks_per_side, chunk{});
    evaluate_cells(surface, assets::scatter_cells_rect{0, 0, m_cells_per_side, m_cells_per_side});
}

void runtime::scatter_component::evaluate_cells(const assets::scatter_surface& surface,
                                                const assets::scatter_cells_rect& cells)
{
    if (cells.empty() || m_chunks_per_side == 0)
    {
        return;
    }
    const uint32_t first_x = cells.min_x / chunk_cells;
    const uint32_t first_y = cells.min_y / chunk_cells;
    const uint32_t last_x = std::min((cells.max_x - 1u) / chunk_cells, m_chunks_per_side - 1u);
    const uint32_t last_y = std::min((cells.max_y - 1u) / chunk_cells, m_chunks_per_side - 1u);
    for (uint32_t y = first_y; y <= last_y; ++y)
    {
        for (uint32_t x = first_x; x <= last_x; ++x)
        {
            const assets::scatter_cells_rect area{x * chunk_cells,
                                                  y * chunk_cells,
                                                  std::min((x + 1u) * chunk_cells, m_cells_per_side),
                                                  std::min((y + 1u) * chunk_cells, m_cells_per_side)};
            chunk& piece = m_chunks[static_cast<std::size_t>(y) * m_chunks_per_side + x];
            piece.placements.clear();
            assets::scatter_cells(surface, rule, area, piece.placements);
            m_cells_evaluated += static_cast<uint64_t>(area.max_x - area.min_x) * (area.max_y - area.min_y);
        }
    }
    m_instances_dirty = true;
}

void runtime::scatter_component::build_transforms(const core::math::mat4& terrain_world)
{
    const std::vector<assets::scatter_placement> drawn = placements();
    std::size_t available = 0;
    if (m_baked.has_value())
    {
        available = m_baked->size();
    }
    else
    {
        for (const chunk& piece : m_chunks)
        {
            available += piece.placements.size();
        }
    }
    if (available > drawn.size())
    {
        LOG_WRN("runtime::scatter_component: the rule places %zu copies; only the first %u are drawn",
                available,
                max_instances);
    }
    m_transforms.resize(drawn.size());
    for (std::size_t i = 0; i < drawn.size(); ++i)
    {
        m_transforms[i] = terrain_world * assets::scatter_transform(drawn[i], rule.align_to_normal);
    }
    m_instance_count = static_cast<uint32_t>(drawn.size());
}

void runtime::scatter_component::extract(const node& owner)
{
    m_cells_evaluated = 0;
    const node* terrain_node = nullptr;
    const terrain_component* terrain = find_terrain(owner, terrain_node);

    if (terrain == nullptr)
    {
        if (m_instance_count != 0 || m_terrain != nullptr)
        {
            m_chunks.clear();
            m_transforms.clear();
            m_instance_count = 0;
            m_instances_dirty = true;
        }
        m_terrain = nullptr;
    }
    else if (m_baked.has_value())
    {
        if (m_full_pending || terrain != m_terrain || terrain_node->world_version() != m_terrain_world_version ||
            m_applied_rule != rule)
        {
            m_terrain = terrain;
            m_applied_rule = rule;
            m_full_pending = false;
            m_instances_dirty = true;
        }
    }
    else
    {
        assets::scatter_surface surface;
        surface.field = terrain->heightfield();
        surface.splat = &terrain->splat_map();
        surface.mask = &m_mask;
        const bool full = m_full_pending || terrain != m_terrain || m_applied_rule != rule ||
                          terrain->maps_revision() != m_maps_revision;
        if (full)
        {
            evaluate_all(surface);
        }
        else if (terrain->edit_revision() != m_edit_revision)
        {
            const std::optional<assets::terrain_rect> edited = terrain->edited_since(m_edit_revision);
            if (!edited.has_value())
            {
                evaluate_all(surface);
            }
            else if (!edited->empty())
            {
                evaluate_cells(surface,
                               assets::scatter_cells_of_samples(
                                   rule, surface.field, edited->min_x, edited->min_y, edited->max_x, edited->max_y));
            }
        }
        m_terrain = terrain;
        m_applied_rule = rule;
        m_maps_revision = terrain->maps_revision();
        m_edit_revision = terrain->edit_revision();
        m_full_pending = false;
    }

    if (terrain_node != nullptr && terrain_node->world_version() != m_terrain_world_version)
    {
        m_terrain_world_version = terrain_node->world_version();
        m_instances_dirty = true;
    }
    if (m_instances_dirty)
    {
        if (terrain_node != nullptr)
        {
            build_transforms(terrain_node->world_matrix());
        }
        if (m_source != nullptr)
        {
            m_source->reserve_instances(m_instance_count);
            m_source->set_instance_transforms(0, m_transforms);
            m_source->set_instance_count(m_instance_count);
        }
        m_instances_dirty = false;
    }

    if (m_active)
    {
        update_proxy(services_of(owner));
    }
}

void runtime::scatter_component::update_proxy(const engine_services* services)
{
    if (m_world == nullptr || m_mesh == nullptr)
    {
        return;
    }
    if (m_material == nullptr && !m_material_failed)
    {
        if (services == nullptr || services->renderer == nullptr)
        {
            return;
        }
        standard_material_description description;
        description.instanced = true;
        // The material reads the vertex records the mesh has.
        description.tangents = m_mesh->format == assets::vertex_format::position_uv_normal_tangent;
        m_material = acquire_standard_material(*services->renderer, description, services->assets);
        m_material_failed = m_material == nullptr;
    }
    if (m_material == nullptr)
    {
        return;
    }
    if (m_source == nullptr)
    {
        m_source = rendering_engine::instanced_mesh::create(m_material.get(), std::max(m_instance_count, 1u));
        m_source->set_geometry(m_mesh);
        m_source->set_instance_count(m_instance_count);
    }
    if (!m_proxy.valid())
    {
        m_proxy = m_world->create_mesh(in_render_space(m_source->describe(), *m_world), core::math::mat4{1.0f});
        // A new proxy's snapshot is empty: every record goes to it.
        m_source->set_instance_transforms(0, m_transforms);
        m_described_revision = 0;
    }
    const uint64_t revision = m_source->revision();
    if (revision != m_described_revision)
    {
        m_world->set_mesh_source(m_proxy, in_render_space(m_source->describe(), *m_world));
        m_source->write_instances(*m_world, m_proxy);
        m_described_revision = revision;
    }
}

void runtime::scatter_component::destroy_proxy()
{
    if (m_world != nullptr && m_proxy.valid())
    {
        m_world->destroy_mesh(m_proxy);
    }
    m_proxy = {};
}
