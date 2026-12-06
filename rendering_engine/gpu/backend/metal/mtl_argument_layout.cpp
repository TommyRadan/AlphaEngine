// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/metal/mtl_argument_layout.hpp>

#include <algorithm>

namespace rendering_engine::gpu::backend::metal
{
    std::optional<argument_layout> make_argument_layout(const bind_group_layout_descriptor& descriptor,
                                                        std::string& error)
    {
        std::vector<bind_group_layout_entry> entries;
        for (const bind_group_layout_entry& entry : descriptor.entries)
        {
            if (entry.kind != binding_kind::sampler)
            {
                entries.push_back(entry);
            }
        }
        std::sort(entries.begin(),
                  entries.end(),
                  [](const bind_group_layout_entry& a, const bind_group_layout_entry& b)
                  { return a.binding < b.binding; });

        argument_layout layout{};
        for (const bind_group_layout_entry& entry : entries)
        {
            argument_slot slot{};
            slot.binding = entry.binding;
            slot.kind = entry.kind;
            slot.dimension = entry.dimension;
            slot.access = entry.storage_access_mode;
            slot.stages = entry.stages;
            slot.member = layout.member_count++;
            if (has_sampler_binding(entry))
            {
                slot.has_sampler = true;
                slot.sampler_member = layout.member_count++;
            }
            if (entry.has_dynamic_offset)
            {
                if (layout.dynamic_count == max_dynamic_offsets_per_group)
                {
                    error = "more than " + std::to_string(max_dynamic_offsets_per_group) +
                            " dynamic offsets in one bind group";
                    return std::nullopt;
                }
                slot.dynamic_offset = true;
                slot.dynamic_index = layout.dynamic_count++;
            }
            layout.slots.push_back(slot);
        }
        return layout;
    }
} // namespace rendering_engine::gpu::backend::metal
