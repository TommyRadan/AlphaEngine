// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_layout_tables.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    d3d12_layout_tables make_layout_tables(const bind_group_layout_descriptor& descriptor)
    {
        d3d12_layout_tables tables{};
        for (const bind_group_layout_entry& entry : descriptor.entries)
        {
            d3d12_layout_slot slot{};
            slot.entry = entry;
            switch (entry.kind)
            {
            case binding_kind::uniform_buffer:
                if (entry.has_dynamic_offset)
                {
                    slot.root_cbv = true;
                    ++tables.dynamic_count;
                }
                else
                {
                    slot.table_slot = tables.table_size++;
                }
                break;
            case binding_kind::storage_buffer:
                // Bound as a root view by its address, in no table.
                break;
            case binding_kind::texture:
                slot.table_slot = tables.table_size++;
                // A texture without its own sampler takes no sampler-table
                // entry: the shader reads it through another slot's.
                if (has_sampler_binding(entry))
                {
                    slot.sampler_slot = tables.sampler_table_size++;
                }
                break;
            case binding_kind::storage_texture:
                slot.table_slot = tables.table_size++;
                break;
            case binding_kind::sampler:
                // Read through the texture slot at the same binding.
                continue;
            case binding_kind::acceleration_structure:
                // A shader resource view of the structure, in the table.
                slot.table_slot = tables.table_size++;
                break;
            }
            tables.slots.push_back(slot);
        }
        return tables;
    }
} // namespace rendering_engine::gpu::backend::d3d12
