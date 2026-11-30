// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/transient_aliasing.hpp>

#include <algorithm>
#include <numeric>

namespace rendering_engine
{
    namespace
    {
        uint64_t align_up(uint64_t value, uint64_t alignment) noexcept
        {
            return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
        }

        bool lifetimes_overlap(const alias_request& a, const alias_request& b) noexcept
        {
            return a.first <= b.last && b.first <= a.last;
        }

        // A memory range of a heap taken, for the lifetime of the request
        // that holds it.
        struct taken
        {
            uint64_t begin{0};
            uint64_t end{0};
            size_t request{0};
        };
    } // namespace

    uint64_t alias_plan::total_size() const noexcept
    {
        return std::accumulate(
            heaps.begin(), heaps.end(), uint64_t{0}, [](uint64_t sum, const alias_heap& h) { return sum + h.size; });
    }

    alias_plan plan_aliasing(std::span<const alias_request> requests)
    {
        alias_plan plan;
        plan.placements.resize(requests.size());

        std::vector<size_t> order(requests.size());
        std::iota(order.begin(), order.end(), size_t{0});
        std::stable_sort(
            order.begin(), order.end(), [&](size_t a, size_t b) { return requests[a].size > requests[b].size; });

        std::vector<std::vector<taken>> members;
        std::vector<taken> live;
        for (const size_t index : order)
        {
            const alias_request& r = requests[index];
            bool placed = false;
            for (size_t h = 0; h < plan.heaps.size() && r.memory_type_bits != 0; ++h)
            {
                alias_heap& heap = plan.heaps[h];
                if ((heap.memory_type_bits & r.memory_type_bits) == 0)
                {
                    continue;
                }
                // The lowest aligned offset clear of every range held by a
                // resource alive at the same time.
                live.clear();
                for (const taken& t : members[h])
                {
                    if (lifetimes_overlap(requests[t.request], r))
                    {
                        live.push_back(t);
                    }
                }
                std::sort(live.begin(), live.end(), [](const taken& a, const taken& b) { return a.begin < b.begin; });
                uint64_t candidate = 0;
                for (const taken& t : live)
                {
                    if (align_up(candidate, r.alignment) + r.size <= t.begin)
                    {
                        break;
                    }
                    candidate = std::max(candidate, t.end);
                }
                const uint64_t offset = align_up(candidate, r.alignment);
                members[h].push_back({offset, offset + r.size, index});
                heap.size = std::max(heap.size, offset + r.size);
                heap.memory_type_bits &= r.memory_type_bits;
                heap.alignment = std::max(heap.alignment, r.alignment);
                plan.placements[index] = {h, offset};
                placed = true;
                break;
            }
            if (!placed)
            {
                plan.placements[index] = {plan.heaps.size(), 0};
                plan.heaps.push_back({r.size, r.memory_type_bits, std::max<uint64_t>(r.alignment, 1)});
                members.push_back({{0, r.size, index}});
                // A request with no memory type shares with nothing.
                if (r.memory_type_bits == 0)
                {
                    plan.heaps.back().memory_type_bits = 0;
                }
            }
        }
        return plan;
    }
} // namespace rendering_engine
