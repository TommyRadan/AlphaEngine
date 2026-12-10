// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/destructible_component.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/debris_pool.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace
{
    struct fracture_cache
    {
        std::mutex mutex;
        std::unordered_map<std::string, std::weak_ptr<const runtime::fracture_asset>> loaded;
    };

    fracture_cache& loaded_fractures()
    {
        static fracture_cache cache;
        return cache;
    }

    // A finite value at or above @p low, else @p fallback.
    float at_least(float value, float low, float fallback)
    {
        return std::isfinite(value) && value >= low ? value : fallback;
    }
} // namespace

std::shared_ptr<const runtime::fracture_asset> runtime::load_fracture(const std::string& path,
                                                                      const engine_services* services)
{
    fracture_cache& cache = loaded_fractures();
    {
        const std::lock_guard lock{cache.mutex};
        std::erase_if(cache.loaded, [](const auto& entry) { return entry.second.expired(); });
        if (const auto found = cache.loaded.find(path); found != cache.loaded.end())
        {
            if (std::shared_ptr<const fracture_asset> held = found->second.lock())
            {
                return held;
            }
        }
    }
    std::optional<assets::fractured_mesh> mesh;
    std::string error;
    // In cooked content the source is gone and its cooked pieces stand in.
    std::optional<std::string> cooked;
    if (services != nullptr && services->asset_database != nullptr)
    {
        cooked = services->asset_database->cooked_path_of(path);
    }
    if (cooked.has_value())
    {
        std::vector<std::byte> bytes;
        if (!core::default_vfs().read_file(core::os::utf8_path(*cooked), bytes, &error))
        {
            LOG_ERR("runtime::load_fracture: could not read '%s': %s", cooked->c_str(), error.c_str());
            return nullptr;
        }
        mesh = assets::read_cooked_fracture(bytes, &error);
    }
    else
    {
        std::string text;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_ERR("runtime::load_fracture: could not read '%s': %s", path.c_str(), error.c_str());
            return nullptr;
        }
        const std::optional<assets::fracture_settings> settings = assets::parse_fracture_settings(text, path, &error);
        if (settings.has_value())
        {
            mesh = assets::build_fracture(*settings, &error);
        }
    }
    if (!mesh.has_value())
    {
        LOG_ERR("runtime::load_fracture: '%s' is not a fracture: %s", path.c_str(), error.c_str());
        return nullptr;
    }
    auto asset = std::make_shared<fracture_asset>();
    asset->path = path;
    asset->mesh = std::move(*mesh);
    const std::lock_guard lock{cache.mutex};
    cache.loaded[path] = asset;
    return asset;
}

runtime::destructible_component::destructible_component(std::shared_ptr<const fracture_asset> fracture,
                                                        const destructible_settings& settings)
    : m_fracture{std::move(fracture)}
{
    set_settings(settings);
}

void runtime::destructible_component::set_fracture(std::shared_ptr<const fracture_asset> fracture)
{
    m_fracture = std::move(fracture);
}

void runtime::destructible_component::set_settings(const destructible_settings& settings)
{
    set_break_impulse(settings.break_impulse);
    set_density(settings.density);
    set_debris_lifetime(settings.debris_lifetime);
    set_burst_speed(settings.burst_speed);
}

void runtime::destructible_component::set_break_impulse(float impulse)
{
    m_settings.break_impulse = at_least(impulse, 0.0f, destructible_settings{}.break_impulse);
}

void runtime::destructible_component::set_density(float density)
{
    m_settings.density = std::isfinite(density) && density > 0.0f ? density : destructible_settings{}.density;
}

void runtime::destructible_component::set_debris_lifetime(float seconds)
{
    m_settings.debris_lifetime = at_least(seconds, 0.0f, destructible_settings{}.debris_lifetime);
}

void runtime::destructible_component::set_burst_speed(float speed)
{
    m_settings.burst_speed = at_least(speed, 0.0f, destructible_settings{}.burst_speed);
}

bool runtime::destructible_component::break_apart(node& owner,
                                                  const core::math::dvec3& point,
                                                  const core::math::vec3& impulse)
{
    if (m_broken || m_fracture == nullptr || m_fracture->mesh.pieces.empty())
    {
        return false;
    }
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->debris == nullptr)
    {
        return false;
    }
    return services->debris->request_break(owner, point, impulse);
}

void runtime::destructible_component::restore(node& owner)
{
    m_broken = false;
    // Deferred, so a behaviour's hook may restore its node.
    if (scene* owning = owner.scene())
    {
        owning->defer_set_active(owner, true);
    }
    else
    {
        owner.set_active(true);
    }
}
