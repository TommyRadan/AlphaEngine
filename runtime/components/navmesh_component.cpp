// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/navmesh_component.hpp>

#include <runtime/engine_services.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/node.hpp>

namespace runtime
{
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
        m_world->set_source(*m_scene, m_settings);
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
            m_world->set_source(*m_scene, m_settings);
        }
    }
} // namespace runtime
