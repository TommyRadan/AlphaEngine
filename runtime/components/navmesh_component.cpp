// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/navmesh_component.hpp>

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    namespace
    {
        // The baked mesh as the world takes it, sharing the component's.
        std::shared_ptr<const assets::navmesh::baked_mesh> mesh_of(const std::shared_ptr<const baked_navmesh>& baked)
        {
            return baked != nullptr ? std::shared_ptr<const assets::navmesh::baked_mesh>{baked, &baked->mesh} : nullptr;
        }
    } // namespace

    std::shared_ptr<const baked_navmesh>
    load_baked_navmesh(const std::string& path, const assets::asset_database* database, std::string* error)
    {
        std::vector<std::byte> bytes;
        std::string problem;
        const std::optional<std::string> cooked = database != nullptr ? database->cooked_path_of(path) : std::nullopt;
        if (!core::default_vfs().read_file(core::os::utf8_path(cooked.value_or(path)), bytes, &problem))
        {
            if (error != nullptr)
            {
                *error = std::move(problem);
            }
            return nullptr;
        }
        std::optional<assets::navmesh::baked_mesh> mesh = assets::navmesh::read_baked_mesh(bytes, problem);
        if (!mesh)
        {
            if (error != nullptr)
            {
                *error = std::move(problem);
            }
            return nullptr;
        }
        return std::make_shared<const baked_navmesh>(baked_navmesh{path, std::move(*mesh)});
    }

    navmesh_component::navmesh_component(const assets::navmesh::build_settings& settings) : m_settings{settings} {}

    void navmesh_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        if (services == nullptr || services->navigation == nullptr || owner.scene() == nullptr)
        {
            return;
        }
        m_world = services->navigation;
        m_scene = owner.scene();
        m_origin = navigation::world::origin_near(owner.world_position());
        m_world->set_source(*m_scene, m_settings, mesh_of(m_baked), m_origin);
    }

    void navmesh_component::on_destroy()
    {
        if (m_world != nullptr && m_scene != nullptr)
        {
            m_world->clear_source(*m_scene);
        }
        m_world = nullptr;
        m_scene = nullptr;
    }

    void navmesh_component::set_settings(const assets::navmesh::build_settings& settings)
    {
        m_settings = settings;
        if (m_world != nullptr && m_scene != nullptr)
        {
            m_world->set_source(*m_scene, m_settings, mesh_of(m_baked), m_origin);
        }
    }

    void navmesh_component::set_baked(std::shared_ptr<const baked_navmesh> baked)
    {
        m_baked = std::move(baked);
        if (m_world != nullptr && m_scene != nullptr)
        {
            m_world->set_source(*m_scene, m_settings, mesh_of(m_baked), m_origin);
        }
    }
} // namespace runtime
