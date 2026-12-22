// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/particles/particle_spawner.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        // The most cycles one step walks for their bursts: a step longer
        // than that (a hitch over a very short cycle) counts the bursts of
        // its last cycles only, and its rate in full.
        constexpr double max_cycles_a_step = 1024.0;
    } // namespace

    particle_emitter_controls resolve_particle_controls(const assets::particle_emitter& emitter,
                                                        std::span<const core::math::vec4> parameters)
    {
        particle_emitter_controls controls{};
        for (const assets::particle_binding& binding : emitter.bindings)
        {
            if (binding.parameter >= parameters.size())
            {
                continue;
            }
            const core::math::vec4& value = parameters[binding.parameter];
            const float scale = std::max(value.x, 0.0f);
            switch (binding.property)
            {
            case assets::particle_property::rate:
                controls.rate = scale;
                break;
            case assets::particle_property::burst:
                controls.burst = scale;
                break;
            case assets::particle_property::lifetime:
                controls.lifetime = scale;
                break;
            case assets::particle_property::speed:
                controls.speed = scale;
                break;
            case assets::particle_property::size:
                controls.size = scale;
                break;
            case assets::particle_property::gravity:
                controls.gravity = scale;
                break;
            case assets::particle_property::drag:
                controls.drag = scale;
                break;
            case assets::particle_property::wind:
                controls.wind = scale;
                break;
            case assets::particle_property::noise:
                controls.noise = scale;
                break;
            case assets::particle_property::attractor:
                controls.attractor = scale;
                break;
            case assets::particle_property::color:
                controls.color = value;
                break;
            case assets::particle_property::attractor_position:
                controls.attractor_position_set = true;
                controls.attractor_position = {value.x, value.y, value.z};
                break;
            }
        }
        return controls;
    }

    void default_particle_parameters(const assets::particle_effect& effect, std::vector<core::math::vec4>& out)
    {
        out.clear();
        out.reserve(effect.parameters.size());
        for (const assets::particle_parameter& parameter : effect.parameters)
        {
            out.push_back(parameter.value);
        }
    }

    void particle_spawner::play() noexcept
    {
        m_time = 0.0;
        m_carry = 0.0;
        m_playing = true;
    }

    void particle_spawner::stop() noexcept
    {
        m_playing = false;
        m_carry = 0.0;
    }

    void particle_spawner::clear() noexcept
    {
        m_live_remaining = 0.0;
    }

    uint32_t particle_spawner::advance(const assets::particle_emitter& emitter,
                                       double dt,
                                       const particle_emitter_controls& controls) noexcept
    {
        if (!(dt > 0.0))
        {
            return 0;
        }
        const bool was_emitting = emitting(emitter);
        const double start = m_time - static_cast<double>(emitter.start_delay);
        m_time += dt;
        m_live_remaining = std::max(m_live_remaining - dt, 0.0);
        if (!m_playing || !was_emitting)
        {
            return 0;
        }

        // The step's share of the emission, [from, to) in seconds since the
        // delay ended, clipped to the one cycle of an emitter that does not
        // loop.
        const double duration = std::max(static_cast<double>(emitter.duration), 1e-6);
        double from = std::max(start, 0.0);
        double to = start + dt;
        if (!emitter.looping)
        {
            to = std::min(to, duration);
        }
        if (to <= from)
        {
            return 0;
        }

        const double owed =
            m_carry + static_cast<double>(emitter.rate) * static_cast<double>(controls.rate) * (to - from);
        // A whole particle owed up to rounding counts as owed, so steps
        // that add up to a second spawn the full rate.
        double count = std::floor(owed + 1e-9);
        m_carry = std::max(owed - count, 0.0);

        if (!emitter.bursts.empty())
        {
            from = std::max(from, to - max_cycles_a_step * duration);
            const double first_cycle = emitter.looping ? std::floor(from / duration) : 0.0;
            for (double cycle = first_cycle; cycle * duration < to; cycle += 1.0)
            {
                const double cycle_start = cycle * duration;
                for (const assets::particle_burst& burst : emitter.bursts)
                {
                    for (uint32_t k = 0; k < burst.cycles; ++k)
                    {
                        const double offset = static_cast<double>(burst.time) +
                                              static_cast<double>(k) * static_cast<double>(burst.interval);
                        if (offset >= duration)
                        {
                            break;
                        }
                        const double at = cycle_start + offset;
                        if (at >= from && at < to)
                        {
                            count += std::round(static_cast<double>(burst.count) * static_cast<double>(controls.burst));
                        }
                    }
                }
                if (!emitter.looping)
                {
                    break;
                }
            }
        }

        const auto spawned = static_cast<uint32_t>(std::min(count, static_cast<double>(emitter.max_particles)));
        if (spawned != 0)
        {
            m_live_remaining = std::max(
                m_live_remaining, static_cast<double>(emitter.lifetime.max) * static_cast<double>(controls.lifetime));
        }
        return spawned;
    }

    bool particle_spawner::emitting(const assets::particle_emitter& emitter) const noexcept
    {
        return m_playing && (emitter.looping ||
                             m_time < static_cast<double>(emitter.start_delay) + static_cast<double>(emitter.duration));
    }

    bool particle_spawner::alive(const assets::particle_emitter& emitter) const noexcept
    {
        return emitting(emitter) || m_live_remaining > 0.0;
    }
} // namespace rendering_engine
