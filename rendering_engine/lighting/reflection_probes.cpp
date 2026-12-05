// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/reflection_probes.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace rendering_engine
{
    namespace
    {
        float sign_not_zero(float value) noexcept
        {
            return value >= 0.0f ? 1.0f : -1.0f;
        }

        // A column of @p m as a vector.
        core::math::vec3 column(const core::math::mat4& m, int index) noexcept
        {
            const float* data = m.data() + static_cast<std::ptrdiff_t>(index) * 4;
            return core::math::vec3{data[0], data[1], data[2]};
        }

        // @p axis normalised, or @p fallback where it has no length.
        core::math::vec3 unit_or(const core::math::vec3& axis, const core::math::vec3& fallback) noexcept
        {
            const float length = core::math::length(axis);
            return length > 1e-12f ? axis * (1.0f / length) : fallback;
        }
    } // namespace

    core::math::vec2 octahedral_encode(const core::math::vec3& direction) noexcept
    {
        const float l1 = std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z);
        if (l1 <= 0.0f)
        {
            return core::math::vec2{0.5f, 0.5f};
        }
        float x = direction.x / l1;
        float y = direction.y / l1;
        if (direction.z < 0.0f)
        {
            const float folded_x = (1.0f - std::abs(y)) * sign_not_zero(x);
            const float folded_y = (1.0f - std::abs(x)) * sign_not_zero(y);
            x = folded_x;
            y = folded_y;
        }
        return core::math::vec2{x * 0.5f + 0.5f, y * 0.5f + 0.5f};
    }

    core::math::vec3 octahedral_decode(const core::math::vec2& uv) noexcept
    {
        const float x = uv.x * 2.0f - 1.0f;
        const float y = uv.y * 2.0f - 1.0f;
        const float z = 1.0f - std::abs(x) - std::abs(y);
        // Below the plane the corners fold back over the edges.
        const float t = std::max(-z, 0.0f);
        const core::math::vec3 direction{x - t * sign_not_zero(x), y - t * sign_not_zero(y), z};
        return core::math::normalize(direction);
    }

    core::math::vec3 box_project(const core::math::vec3& local_position,
                                 const core::math::vec3& local_direction,
                                 const core::math::vec3& half_extents) noexcept
    {
        const float position[3] = {local_position.x, local_position.y, local_position.z};
        const float direction[3] = {local_direction.x, local_direction.y, local_direction.z};
        const float extents[3] = {half_extents.x, half_extents.y, half_extents.z};
        float exit = std::numeric_limits<float>::max();
        for (int axis = 0; axis < 3; ++axis)
        {
            if (std::abs(position[axis]) > extents[axis])
            {
                return local_direction;
            }
            if (direction[axis] == 0.0f)
            {
                continue;
            }
            // The face the ray leaves through along this axis.
            const float face = direction[axis] > 0.0f ? extents[axis] : -extents[axis];
            exit = std::min(exit, (face - position[axis]) / direction[axis]);
        }
        if (exit == std::numeric_limits<float>::max())
        {
            return local_direction;
        }
        return unit_or(local_position + local_direction * exit, local_direction);
    }

    float reflection_probe_influence(const core::math::vec3& local_position,
                                     const core::math::vec3& half_extents,
                                     float blend_distance) noexcept
    {
        // How far inside the box the point is, from the nearest face.
        const float depth = std::min({half_extents.x - std::abs(local_position.x),
                                      half_extents.y - std::abs(local_position.y),
                                      half_extents.z - std::abs(local_position.z)});
        if (depth < 0.0f)
        {
            return 0.0f;
        }
        if (blend_distance <= 0.0f)
        {
            return 1.0f;
        }
        return std::clamp(depth / blend_distance, 0.0f, 1.0f);
    }

    core::math::mat4 reflection_probe_world_to_local(const core::math::mat4& world) noexcept
    {
        const core::math::vec3 x = unit_or(column(world, 0), core::math::vec3{1.0f, 0.0f, 0.0f});
        const core::math::vec3 y = unit_or(column(world, 1), core::math::vec3{0.0f, 1.0f, 0.0f});
        const core::math::vec3 z = unit_or(column(world, 2), core::math::vec3{0.0f, 0.0f, 1.0f});
        const core::math::vec3 t = column(world, 3);

        // The inverse of a rotation and a translation: the rotation's
        // transpose, and the translation rotated back and negated.
        core::math::mat4 local{1.0f};
        float* m = local.data();
        // Row r of the result is world axis r; m is column-major.
        const core::math::vec3 axes[3] = {x, y, z};
        for (int row = 0; row < 3; ++row)
        {
            const core::math::vec3& axis = axes[row];
            m[0 * 4 + row] = axis.x;
            m[1 * 4 + row] = axis.y;
            m[2 * 4 + row] = axis.z;
            m[3 * 4 + row] = -core::math::dot(axis, t);
        }
        return local;
    }

    void pack_reflection_probes(std::span<const reflection_probe_entry> probes, std::vector<gpu_reflection_probe>& out)
    {
        out.clear();
        std::vector<std::size_t> order;
        order.reserve(probes.size());
        for (std::size_t index = 0; index < probes.size(); ++index)
        {
            if (probes[index].proxy != nullptr && probes[index].proxy->enabled)
            {
                order.push_back(index);
            }
        }
        const auto volume = [](const reflection_probe_proxy& proxy)
        { return proxy.half_extents.x * proxy.half_extents.y * proxy.half_extents.z; };
        std::stable_sort(order.begin(),
                         order.end(),
                         [&](std::size_t a, std::size_t b)
                         {
                             const reflection_probe_proxy& first = *probes[a].proxy;
                             const reflection_probe_proxy& second = *probes[b].proxy;
                             if (first.priority != second.priority)
                             {
                                 return first.priority > second.priority;
                             }
                             return volume(first) < volume(second);
                         });

        out.reserve(order.size());
        for (const std::size_t index : order)
        {
            const reflection_probe_proxy& proxy = *probes[index].proxy;
            gpu_reflection_probe packed{};
            packed.world_to_local = reflection_probe_world_to_local(proxy.world);
            packed.extents = core::math::vec4{proxy.half_extents, std::max(proxy.blend_distance, 0.0f)};
            packed.bounds = core::math::vec4{column(proxy.world, 3), core::math::length(proxy.half_extents)};
            packed.params =
                core::math::vec4{std::max(proxy.intensity, 0.0f), static_cast<float>(probes[index].layer), 0.0f, 0.0f};
            out.push_back(packed);
        }
    }

    reflection_probe_schedule::reflection_probe_schedule(uint32_t layers) : m_layers(layers) {}

    void reflection_probe_schedule::update(std::span<const reflection_probe_state> probes)
    {
        // Free the layers of probes that are gone or disabled.
        for (std::size_t layer = 0; layer < m_layers.size(); ++layer)
        {
            slot& held = m_layers[layer];
            if (!held.probe.valid())
            {
                continue;
            }
            const auto found = std::find_if(probes.begin(),
                                            probes.end(),
                                            [&](const reflection_probe_state& state)
                                            { return state.probe == held.probe && state.enabled; });
            if (found == probes.end())
            {
                held = slot{};
                if (m_current == layer)
                {
                    m_current.reset();
                }
                continue;
            }
            held.revision = found->revision;
            if (held.baked != found->baked)
            {
                // Its layer holds neither kind of capture until the new one
                // is uploaded or captured.
                held.baked = found->baked;
                held.ready = false;
                held.next_face = 0;
                if (m_current == layer)
                {
                    m_current.reset();
                }
                continue;
            }
            // A probe that moved mid-capture starts over.
            if (m_current == layer && held.capturing_revision != held.revision)
            {
                held.next_face = 0;
                held.capturing_revision = held.revision;
            }
        }

        // Give the probes without a layer a free one, in creation order.
        for (const reflection_probe_state& state : probes)
        {
            if (!state.enabled || layer_of(state.probe).has_value())
            {
                continue;
            }
            const auto free = std::find_if(
                m_layers.begin(), m_layers.end(), [](const slot& candidate) { return !candidate.probe.valid(); });
            if (free == m_layers.end())
            {
                break;
            }
            *free = slot{};
            free->probe = state.probe;
            free->revision = state.revision;
            free->baked = state.baked;
        }
    }

    std::optional<reflection_probe_capture> reflection_probe_schedule::next() const
    {
        std::optional<uint32_t> layer = m_current;
        if (!layer.has_value())
        {
            for (std::size_t candidate = 0; candidate < m_layers.size(); ++candidate)
            {
                const slot& held = m_layers[candidate];
                if (held.probe.valid() && !held.baked && (!held.ready || held.captured_revision != held.revision))
                {
                    layer = static_cast<uint32_t>(candidate);
                    break;
                }
            }
        }
        if (!layer.has_value())
        {
            return std::nullopt;
        }
        const slot& held = m_layers[*layer];
        reflection_probe_capture capture{};
        capture.probe = held.probe;
        capture.layer = *layer;
        capture.face = held.next_face;
        return capture;
    }

    void reflection_probe_schedule::captured(const reflection_probe_capture& capture)
    {
        if (capture.layer >= m_layers.size())
        {
            return;
        }
        slot& held = m_layers[capture.layer];
        if (held.probe != capture.probe || held.next_face != capture.face)
        {
            return;
        }
        if (capture.face == 0)
        {
            held.capturing_revision = held.revision;
        }
        m_current = capture.layer;
        ++held.next_face;
        if (held.next_face == reflection_probe_faces)
        {
            held.ready = true;
            held.captured_revision = held.capturing_revision;
            held.next_face = 0;
            m_current.reset();
        }
    }

    void reflection_probe_schedule::baked_uploaded(reflection_probe_proxy_handle probe)
    {
        const std::optional<uint32_t> layer = layer_of(probe);
        if (layer.has_value() && m_layers[*layer].baked)
        {
            m_layers[*layer].ready = true;
        }
    }

    std::optional<uint32_t> reflection_probe_schedule::layer_of(reflection_probe_proxy_handle probe) const noexcept
    {
        for (std::size_t layer = 0; layer < m_layers.size(); ++layer)
        {
            if (m_layers[layer].probe.valid() && m_layers[layer].probe == probe)
            {
                return static_cast<uint32_t>(layer);
            }
        }
        return std::nullopt;
    }

    bool reflection_probe_schedule::ready(reflection_probe_proxy_handle probe) const noexcept
    {
        const std::optional<uint32_t> layer = layer_of(probe);
        return layer.has_value() && m_layers[*layer].ready;
    }
} // namespace rendering_engine
