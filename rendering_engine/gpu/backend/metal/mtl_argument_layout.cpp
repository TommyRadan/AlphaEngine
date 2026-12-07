// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/metal/mtl_argument_layout.hpp>

#include <algorithm>
#include <regex>
#include <string>
#include <vector>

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

    std::string inline_acceleration_structure_members(std::string msl)
    {
        // "constant raytracing::acceleration_structure<...>* name [[id(n)]];"
        static const std::regex member{
            R"((?:constant|device|const device) (raytracing::(?:acceleration_structure<[^>]*>|instance_acceleration_structure))\* (\w+) \[\[id\((\d+)\)\]\];)"};
        std::vector<std::string> names;
        for (std::sregex_iterator it{msl.begin(), msl.end(), member}, end; it != end; ++it)
        {
            names.push_back((*it)[2].str());
        }
        if (names.empty())
        {
            return msl;
        }
        msl = std::regex_replace(msl, member, "$1 $2 [[id($3)]];");
        for (const std::string& name : names)
        {
            // "(*spvDescriptorSet0.name)" reads the structure through the pointer.
            std::string pattern = R"(\(\*(spvDescriptorSet\d+)\.)";
            pattern += name;
            pattern += R"(\))";
            std::string replacement = "$1.";
            replacement += name;
            msl = std::regex_replace(msl, std::regex{pattern}, replacement);
        }
        return msl;
    }
} // namespace rendering_engine::gpu::backend::metal
