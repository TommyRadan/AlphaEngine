// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/physics/physics_layers.hpp>

#include <charconv>
#include <utility>

namespace runtime::physics
{
    collision_layers::collision_layers() noexcept
    {
        m_masks.fill(~std::uint32_t{0});
    }

    void collision_layers::set_collides(std::uint32_t a, std::uint32_t b, bool collide) noexcept
    {
        if (a >= count || b >= count)
        {
            return;
        }
        if (collide)
        {
            m_masks[a] |= std::uint32_t{1} << b;
            m_masks[b] |= std::uint32_t{1} << a;
        }
        else
        {
            m_masks[a] &= ~(std::uint32_t{1} << b);
            m_masks[b] &= ~(std::uint32_t{1} << a);
        }
    }

    std::string_view collision_layers::name(std::uint32_t layer) const noexcept
    {
        return layer < count ? std::string_view{m_names[layer]} : std::string_view{};
    }

    void collision_layers::set_name(std::uint32_t layer, std::string name)
    {
        if (layer < count)
        {
            m_names[layer] = std::move(name);
        }
    }

    std::optional<std::uint32_t> collision_layers::find(std::string_view name) const noexcept
    {
        if (name.empty())
        {
            return std::nullopt;
        }
        for (std::uint32_t layer = 0; layer < count; ++layer)
        {
            if (m_names[layer] == name)
            {
                return layer;
            }
        }
        std::uint32_t number = 0;
        const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), number);
        if (error == std::errc{} && end == name.data() + name.size() && number < count)
        {
            return number;
        }
        return std::nullopt;
    }
} // namespace runtime::physics
