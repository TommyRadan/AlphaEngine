// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/cull_plan.hpp>

#include <bit>

namespace rendering_engine
{
    void cull_plan::clear()
    {
        m_members.clear();
        m_batches.clear();
        m_batch_candidates.clear();
        m_segments.clear();
        m_walks.clear();
        m_record_count = 0;
    }

    std::size_t cull_plan::add_view(std::span<const cull_candidate> candidates, uint32_t view)
    {
        walk added{};
        added.first = m_segments.size();
        const float view_bits = std::bit_cast<float>(view);

        for (std::size_t index = 0; index < candidates.size(); ++index)
        {
            const cull_candidate& candidate = candidates[index];
            if (!candidate.eligible)
            {
                m_segments.push_back(cull_segment{false, static_cast<uint32_t>(index)});
                continue;
            }

            // A run continues while the previous step was a batch of this
            // view with the same key.
            const bool extends = m_segments.size() > added.first && m_segments.back().batch &&
                                 candidates[m_batch_candidates[m_segments.back().index]].key == candidate.key;
            if (!extends)
            {
                gpu_cull_batch batch{};
                batch.first_member = static_cast<uint32_t>(m_members.size());
                batch.first_record = m_record_count;
                batch.view = view;
                m_segments.push_back(cull_segment{true, static_cast<uint32_t>(m_batches.size())});
                m_batches.push_back(batch);
                m_batch_candidates.push_back(index);
            }

            gpu_cull_member member{};
            member.bounds_min = core::math::vec4{candidate.bounds.min, view_bits};
            member.bounds_max = core::math::vec4{candidate.bounds.max, 0.0f};
            member.index_count = candidate.index_count;
            member.first_index = candidate.first_index;
            member.base_vertex = candidate.base_vertex;
            member.draw_index = candidate.draw_index;
            m_members.push_back(member);
            ++m_batches.back().member_count;
            ++m_record_count;
        }

        added.count = m_segments.size() - added.first;
        m_walks.push_back(added);
        return m_walks.size() - 1;
    }
} // namespace rendering_engine
