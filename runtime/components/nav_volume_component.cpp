// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/nav_volume_component.hpp>

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    std::shared_ptr<const baked_nav_volume>
    load_baked_nav_volume(const std::string& path, const assets::asset_database* database, std::string* error)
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
        std::optional<assets::nav_volume::volume> volume = assets::nav_volume::read_volume(bytes, problem);
        if (!volume)
        {
            if (error != nullptr)
            {
                *error = std::move(problem);
            }
            return nullptr;
        }
        return std::make_shared<const baked_nav_volume>(baked_nav_volume{path, std::move(*volume)});
    }

    nav_volume_component::nav_volume_component() : m_state{std::make_unique<navigation::volume_state>()} {}

    nav_volume_component::~nav_volume_component()
    {
        on_destroy();
    }

    nav_volume_component::nav_volume_component(const nav_volume_component& other)
        : m_state{std::make_unique<navigation::volume_state>()}, m_baked{other.m_baked}
    {
        if (other.m_state != nullptr)
        {
            m_state->half_extents = other.m_state->half_extents;
            m_state->settings = other.m_state->settings;
            m_state->baked = other.m_state->baked;
        }
    }

    nav_volume_component& nav_volume_component::operator=(const nav_volume_component& other)
    {
        if (this != &other)
        {
            nav_volume_component copy{other};
            *this = std::move(copy);
        }
        return *this;
    }

    nav_volume_component& nav_volume_component::operator=(nav_volume_component&& other) noexcept
    {
        if (this != &other)
        {
            on_destroy();
            m_state = std::move(other.m_state);
            m_baked = std::move(other.m_baked);
        }
        return *this;
    }

    void nav_volume_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        if (m_state == nullptr || services == nullptr || services->navigation == nullptr)
        {
            return;
        }
        services->navigation->add_volume(owner, *m_state);
    }

    void nav_volume_component::on_destroy()
    {
        if (m_state != nullptr && m_state->attached != nullptr)
        {
            m_state->attached->remove_volume(*m_state);
        }
    }

    core::math::vec3 nav_volume_component::half_extents() const noexcept
    {
        return m_state->half_extents;
    }

    void nav_volume_component::set_half_extents(const core::math::vec3& half_extents)
    {
        m_state->half_extents = half_extents;
        m_state->dirty = true;
    }

    float nav_volume_component::voxel_size() const noexcept
    {
        return m_state->settings.voxel_size;
    }

    void nav_volume_component::set_voxel_size(float size)
    {
        m_state->settings.voxel_size = size;
        m_state->dirty = true;
    }

    float nav_volume_component::agent_radius() const noexcept
    {
        return m_state->settings.agent_radius;
    }

    void nav_volume_component::set_agent_radius(float radius)
    {
        m_state->settings.agent_radius = radius;
        m_state->dirty = true;
    }

    void nav_volume_component::set_baked(std::shared_ptr<const baked_nav_volume> baked)
    {
        m_baked = std::move(baked);
        m_state->baked =
            m_baked != nullptr ? std::shared_ptr<const assets::nav_volume::volume>{m_baked, &m_baked->volume} : nullptr;
        m_state->dirty = true;
    }

    bool nav_volume_component::ready() const noexcept
    {
        return m_state != nullptr && !m_state->built.empty();
    }

    std::uint64_t nav_volume_component::builds() const noexcept
    {
        return m_state != nullptr ? m_state->builds : 0;
    }

    bool nav_volume_component::built_from_bake() const noexcept
    {
        return m_state != nullptr && m_state->from_bake;
    }

    const assets::nav_volume::volume& nav_volume_component::volume() const noexcept
    {
        return m_state->built;
    }
} // namespace runtime
