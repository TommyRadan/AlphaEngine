// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/vertex_input.hpp>

#include <algorithm>

namespace rendering_engine::gpu
{
    vertex_input_selection select_vertex_input(std::span<const vertex_buffer_layout> layouts,
                                               std::span<const uint32_t> stage_locations)
    {
        const auto read = [stage_locations](uint32_t location)
        { return std::find(stage_locations.begin(), stage_locations.end(), location) != stage_locations.end(); };

        vertex_input_selection selection;
        selection.buffers.reserve(layouts.size());
        for (const vertex_buffer_layout& layout : layouts)
        {
            vertex_buffer_layout& kept = selection.buffers.emplace_back();
            kept.stride = layout.stride;
            kept.step_mode = layout.step_mode;
            for (const vertex_attribute& attribute : layout.attributes)
            {
                if (read(attribute.location))
                {
                    kept.attributes.push_back(attribute);
                }
            }
        }

        std::vector<uint32_t> missing;
        for (const uint32_t location : stage_locations)
        {
            const bool declared = std::any_of(layouts.begin(),
                                              layouts.end(),
                                              [location](const vertex_buffer_layout& layout)
                                              {
                                                  return std::any_of(layout.attributes.begin(),
                                                                     layout.attributes.end(),
                                                                     [location](const vertex_attribute& attribute)
                                                                     { return attribute.location == location; });
                                              });
            if (!declared && std::find(missing.begin(), missing.end(), location) == missing.end())
            {
                missing.push_back(location);
            }
        }
        std::sort(missing.begin(), missing.end());
        for (const uint32_t location : missing)
        {
            selection.problems += "the vertex stage reads an attribute at location " + std::to_string(location) +
                                  ", which no vertex buffer layout of the pipeline declares\n";
        }
        return selection;
    }
} // namespace rendering_engine::gpu
