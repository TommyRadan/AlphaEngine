// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/surface_cache_lighting.hpp>

#include <algorithm>
#include <tuple>

namespace rendering_engine
{
    void surface_cache_lighting_schedule::configure(uint32_t budget)
    {
        m_budget = budget;
        m_frame = 0;
        m_held.clear();
        m_lit.clear();
    }

    void surface_cache_lighting_schedule::update(std::span<const surface_cache_lighting_instance> instances)
    {
        ++m_frame;
        m_lit.clear();

        struct candidate
        {
            uint32_t tier{0};
            uint64_t lit_frame{0};
            float distance{0.0f};
            uint64_t key{0};
            uint32_t card{0};
        };
        std::vector<candidate> candidates;
        for (const surface_cache_lighting_instance& instance : instances)
        {
            held& state = m_held[instance.key];
            state.seen = m_frame;
            if (state.lit_frame.size() != instance.captured)
            {
                state.lit_frame.resize(instance.captured, 0);
            }
            for (uint32_t card = 0; card < instance.captured; ++card)
            {
                const uint64_t lit_frame = state.lit_frame[card];
                const uint32_t tier = lit_frame == 0 ? 0u : (instance.changed ? 1u : 2u);
                candidates.push_back({tier, lit_frame, instance.distance, instance.key, card});
            }
        }
        for (auto it = m_held.begin(); it != m_held.end();)
        {
            it = it->second.seen != m_frame ? m_held.erase(it) : std::next(it);
        }

        const auto order = [](const candidate& c)
        { return std::make_tuple(c.tier, c.tier == 2 ? c.lit_frame : 0, c.distance, c.key, c.card); };
        const std::size_t count = std::min<std::size_t>(m_budget, candidates.size());
        std::partial_sort(candidates.begin(),
                          candidates.begin() + static_cast<std::ptrdiff_t>(count),
                          candidates.end(),
                          [&](const candidate& a, const candidate& b) { return order(a) < order(b); });
        for (std::size_t i = 0; i < count; ++i)
        {
            m_lit.push_back({candidates[i].key, candidates[i].card});
            m_held[candidates[i].key].lit_frame[candidates[i].card] = m_frame;
        }
    }
} // namespace rendering_engine
