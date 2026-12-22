// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/wgsl.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <alpha/config.hpp>
#include <rendering_engine/gpu/webgpu_limits.hpp>

namespace rendering_engine::gpu
{
    namespace
    {
        // One module-scope statement of a WGSL module: its text, comments
        // removed, and where it starts and ends in the source (its
        // terminating ';' included).
        struct statement
        {
            std::string text;
            std::size_t begin{0};
            std::size_t end{0};
        };

        bool is_identifier_char(char c)
        {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
        }

        // The module-scope statements of `wgsl` that end in ';': each
        // declaration, directive and alias outside a function or struct
        // body. What lies inside braces is skipped, and so is the header of
        // a function or struct, which the brace that opens its body ends.
        std::vector<statement> module_statements(std::string_view wgsl)
        {
            std::vector<statement> statements;
            std::string text;
            std::size_t begin = 0;
            int depth = 0;
            std::size_t i = 0;
            while (i < wgsl.size())
            {
                const char c = wgsl[i];
                if (c == '/' && i + 1 < wgsl.size() && wgsl[i + 1] == '/')
                {
                    while (i < wgsl.size() && wgsl[i] != '\n')
                    {
                        ++i;
                    }
                    continue;
                }
                if (c == '/' && i + 1 < wgsl.size() && wgsl[i + 1] == '*')
                {
                    // Block comments nest in WGSL.
                    int comment_depth = 0;
                    do
                    {
                        if (wgsl.compare(i, 2, "/*") == 0)
                        {
                            ++comment_depth;
                            i += 2;
                        }
                        else if (wgsl.compare(i, 2, "*/") == 0)
                        {
                            --comment_depth;
                            i += 2;
                        }
                        else
                        {
                            ++i;
                        }
                    } while (comment_depth > 0 && i < wgsl.size());
                    text += ' ';
                    continue;
                }
                if (c == '{')
                {
                    ++depth;
                    text.clear();
                }
                else if (c == '}')
                {
                    --depth;
                    text.clear();
                    begin = i + 1;
                }
                else if (depth == 0)
                {
                    if (text.empty() && std::isspace(static_cast<unsigned char>(c)) != 0)
                    {
                        begin = i + 1;
                    }
                    else if (c == ';')
                    {
                        statements.push_back(statement{text, begin, i + 1});
                        text.clear();
                        begin = i + 1;
                    }
                    else
                    {
                        text += c;
                    }
                }
                ++i;
            }
            return statements;
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0)
            {
                text.remove_prefix(1);
            }
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0)
            {
                text.remove_suffix(1);
            }
            return text;
        }

        // The integer argument of the attribute `@name(...)` in `text`.
        std::optional<uint32_t> attribute_value(std::string_view text, std::string_view name)
        {
            std::size_t at = 0;
            while ((at = text.find('@', at)) != std::string_view::npos)
            {
                ++at;
                std::size_t cursor = at;
                while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor])) != 0)
                {
                    ++cursor;
                }
                if (text.compare(cursor, name.size(), name) != 0 ||
                    (cursor + name.size() < text.size() && is_identifier_char(text[cursor + name.size()])))
                {
                    continue;
                }
                cursor = text.find('(', cursor + name.size());
                if (cursor == std::string_view::npos)
                {
                    return std::nullopt;
                }
                ++cursor;
                while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor])) != 0)
                {
                    ++cursor;
                }
                uint32_t value = 0;
                bool digits = false;
                while (cursor < text.size() && std::isdigit(static_cast<unsigned char>(text[cursor])) != 0)
                {
                    value = value * 10 + static_cast<uint32_t>(text[cursor] - '0');
                    digits = true;
                    ++cursor;
                }
                return digits ? std::optional<uint32_t>{value} : std::nullopt;
            }
            return std::nullopt;
        }

        // Where the keyword `var` starts in `text`, as a word; npos without
        // one.
        std::size_t find_var(std::string_view text)
        {
            std::size_t at = 0;
            while ((at = text.find("var", at)) != std::string_view::npos)
            {
                const bool starts = at == 0 || !is_identifier_char(text[at - 1]);
                const bool ends = at + 3 >= text.size() || !is_identifier_char(text[at + 3]);
                if (starts && ends)
                {
                    return at;
                }
                at += 3;
            }
            return std::string_view::npos;
        }

        // The arguments of the template list `<...>` that starts at `open`,
        // split at its top-level commas and trimmed; `close` is set past it.
        std::vector<std::string> template_arguments(std::string_view text, std::size_t open, std::size_t& close)
        {
            std::vector<std::string> arguments;
            std::string current;
            int depth = 0;
            for (std::size_t i = open; i < text.size(); ++i)
            {
                const char c = text[i];
                if (c == '<')
                {
                    if (depth++ == 0)
                    {
                        continue;
                    }
                }
                else if (c == '>')
                {
                    if (--depth == 0)
                    {
                        arguments.emplace_back(trim(current));
                        close = i + 1;
                        return arguments;
                    }
                }
                else if (c == ',' && depth == 1)
                {
                    arguments.emplace_back(trim(current));
                    current.clear();
                    continue;
                }
                current += c;
            }
            close = text.size();
            return arguments;
        }

        wgsl_sample_type sample_type_of(std::string_view type)
        {
            if (type == "i32")
            {
                return wgsl_sample_type::sint_type;
            }
            if (type == "u32")
            {
                return wgsl_sample_type::uint_type;
            }
            return wgsl_sample_type::float_type;
        }

        texture_dimension dimension_of(std::string_view shape)
        {
            if (shape == "3d")
            {
                return texture_dimension::d3;
            }
            if (shape == "cube" || shape == "cube_array")
            {
                return texture_dimension::cube;
            }
            if (shape == "2d_array")
            {
                return texture_dimension::d2_array;
            }
            return texture_dimension::d2;
        }

        // Fills `out` from the declared type `type` and the address space
        // template arguments of `var<...>`; false for a type this does not
        // know.
        bool describe(std::string_view type, const std::vector<std::string>& space, wgsl_binding& out)
        {
            if (!space.empty())
            {
                if (space[0] == "uniform")
                {
                    out.kind = wgsl_resource_kind::uniform_buffer;
                    return true;
                }
                if (space[0] == "storage")
                {
                    out.kind = space.size() > 1 && space[1] == "read_write" ? wgsl_resource_kind::storage_buffer
                                                                            : wgsl_resource_kind::read_only_storage;
                    return true;
                }
                return false;
            }
            std::size_t name_end = 0;
            while (name_end < type.size() && is_identifier_char(type[name_end]))
            {
                ++name_end;
            }
            const std::string_view name = type.substr(0, name_end);
            std::size_t close = 0;
            const std::vector<std::string> arguments = name_end < type.size() && type[name_end] == '<'
                                                           ? template_arguments(type, name_end, close)
                                                           : std::vector<std::string>{};
            if (name == "sampler")
            {
                out.kind = wgsl_resource_kind::sampler;
                return true;
            }
            if (name == "sampler_comparison")
            {
                out.kind = wgsl_resource_kind::comparison_sampler;
                return true;
            }
            if (name == "acceleration_structure")
            {
                out.kind = wgsl_resource_kind::acceleration_structure;
                return true;
            }
            constexpr std::string_view depth_prefix = "texture_depth_";
            constexpr std::string_view storage_prefix = "texture_storage_";
            constexpr std::string_view multisampled_prefix = "texture_multisampled_";
            constexpr std::string_view texture_prefix = "texture_";
            if (name.starts_with(depth_prefix))
            {
                std::string_view shape = name.substr(depth_prefix.size());
                out.kind = wgsl_resource_kind::texture;
                out.sample_type = wgsl_sample_type::depth;
                if (shape.starts_with("multisampled_"))
                {
                    out.multisampled = true;
                    shape.remove_prefix(std::string_view{"multisampled_"}.size());
                }
                out.dimension = dimension_of(shape);
                return true;
            }
            if (name.starts_with(storage_prefix))
            {
                out.kind = wgsl_resource_kind::storage_texture;
                out.dimension = dimension_of(name.substr(storage_prefix.size()));
                if (!arguments.empty())
                {
                    out.storage_format = arguments[0];
                }
                if (arguments.size() > 1)
                {
                    out.access = arguments[1] == "read"    ? storage_access::read_only
                                 : arguments[1] == "write" ? storage_access::write_only
                                                           : storage_access::read_write;
                }
                return true;
            }
            if (name.starts_with(multisampled_prefix))
            {
                out.kind = wgsl_resource_kind::texture;
                out.multisampled = true;
                out.dimension = dimension_of(name.substr(multisampled_prefix.size()));
                out.sample_type = sample_type_of(arguments.empty() ? "f32" : arguments[0]);
                return true;
            }
            if (name.starts_with(texture_prefix))
            {
                out.kind = wgsl_resource_kind::texture;
                out.dimension = dimension_of(name.substr(texture_prefix.size()));
                out.sample_type = sample_type_of(arguments.empty() ? "f32" : arguments[0]);
                return true;
            }
            return false;
        }

        // Removes `name` from the comma-separated list of the directive
        // statement `text` (`enable a, b`, `requires a, b`): the statement
        // as it should read, empty when nothing is left of its list, or the
        // statement unchanged when it is no such directive or lacks `name`.
        std::string without_directive_item(std::string_view text, std::string_view name)
        {
            const std::string_view trimmed = trim(text);
            for (const std::string_view keyword : {std::string_view{"enable"}, std::string_view{"requires"}})
            {
                if (!trimmed.starts_with(keyword) || trimmed.size() == keyword.size() ||
                    is_identifier_char(trimmed[keyword.size()]))
                {
                    continue;
                }
                std::vector<std::string> items;
                bool found = false;
                std::string_view rest = trimmed.substr(keyword.size());
                while (!rest.empty())
                {
                    const std::size_t comma = rest.find(',');
                    const std::string_view item = trim(rest.substr(0, comma));
                    if (item == name)
                    {
                        found = true;
                    }
                    else if (!item.empty())
                    {
                        items.emplace_back(item);
                    }
                    rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
                }
                if (!found)
                {
                    return std::string{text};
                }
                if (items.empty())
                {
                    return {};
                }
                std::string rebuilt{keyword};
                for (std::size_t i = 0; i < items.size(); ++i)
                {
                    rebuilt += (i == 0 ? " " : ", ") + items[i];
                }
                return rebuilt;
            }
            return std::string{text};
        }

        // The engine's texture format a SPIR-V image format (spirv::ImageFormat) names, for the formats the engine
        // has; nothing for any other.
        std::optional<texture_format> texture_format_of_spirv_image_format(uint32_t format)
        {
            switch (format)
            {
            case 1:
                return texture_format::rgba32_float;
            case 2:
                return texture_format::rgba16_float;
            case 3:
                return texture_format::r32_float;
            case 4:
                return texture_format::rgba8_unorm;
            case 6:
                return texture_format::rg32_float;
            case 7:
                return texture_format::rg16_float;
            case 9:
                return texture_format::r16_float;
            case 13:
                return texture_format::rg8_unorm;
            case 15:
                return texture_format::r8_unorm;
            case 33:
                return texture_format::r32_uint;
            default:
                return std::nullopt;
            }
        }

        // A SPIR-V image format as a message names it.
        std::string spirv_image_format_name(uint32_t format)
        {
            switch (format)
            {
            case 1:
                return "rgba32f";
            case 2:
                return "rgba16f";
            case 3:
                return "r32f";
            case 4:
                return "rgba8";
            case 6:
                return "rg32f";
            case 7:
                return "rg16f";
            case 9:
                return "r16f";
            case 13:
                return "rg8";
            case 15:
                return "r8";
            case 33:
                return "r32ui";
            default:
                return "SPIR-V image format " + std::to_string(format);
            }
        }
    } // namespace

    std::optional<wgsl_tier_gap> find_wgsl_tier_gap(std::span<const uint32_t> spirv)
    {
        constexpr uint32_t magic = 0x07230203u;
        constexpr size_t header_words = 5;
        constexpr uint32_t op_capability = 17;
        constexpr uint32_t op_type_image = 25;
        constexpr uint32_t op_image_texel_pointer = 60;
        constexpr uint32_t capability_geometry = 2;
        constexpr uint32_t capability_tessellation = 3;
        constexpr uint32_t capability_int64_atomics = 12;
        constexpr uint32_t capability_ray_query = 4472;
        constexpr uint32_t capability_mesh_shading = 5283;
        constexpr uint32_t capability_runtime_descriptor_array = 5302;
        constexpr uint32_t image_sampled_storage = 2;
        if (spirv.size() < header_words || spirv[0] != magic)
        {
            return std::nullopt;
        }
        const auto left_out = [](const char* feature) { return wgsl_tier_gap{feature, wgsl_tier_response::leave_out}; };
        for (size_t at = header_words; at < spirv.size();)
        {
            const uint32_t count = spirv[at] >> 16;
            if (count == 0 || at + count > spirv.size())
            {
                return std::nullopt;
            }
            const uint32_t opcode = spirv[at] & 0xFFFFu;
            if (opcode == op_capability && count >= 2)
            {
                switch (spirv[at + 1])
                {
                case capability_geometry:
                    return left_out("geometry shaders");
                case capability_tessellation:
                    return left_out("tessellation");
                case capability_ray_query:
                    return left_out("ray queries");
                case capability_mesh_shading:
                    return left_out("mesh shaders");
                case capability_runtime_descriptor_array:
                    return left_out("bindless descriptor arrays");
                case capability_int64_atomics:
                    return wgsl_tier_gap{"64-bit atomics", wgsl_tier_response::refuse};
                default:
                    break;
                }
            }
            if (opcode == op_type_image && count >= 9 && spirv[at + 7] == image_sampled_storage)
            {
                // Format 0, Unknown, names none: the shader's declaration decides, and is not checked here.
                const uint32_t image_format = spirv[at + 8];
                const std::optional<texture_format> format = texture_format_of_spirv_image_format(image_format);
                if (image_format != 0u && (!format.has_value() || webgpu_storage_usage(*format) == 0u))
                {
                    return wgsl_tier_gap{"a storage texture of format " + spirv_image_format_name(image_format),
                                         wgsl_tier_response::leave_out};
                }
            }
            if (opcode == op_image_texel_pointer)
            {
                return left_out("image atomics");
            }
            at += count;
        }
        return std::nullopt;
    }

    std::string wgsl_unsupported_feature(std::span<const uint32_t> spirv)
    {
        const std::optional<wgsl_tier_gap> gap = find_wgsl_tier_gap(spirv);
        return gap.has_value() ? gap->feature : std::string{};
    }

    std::vector<uint32_t> spirv_for_wgsl_translation(std::span<const uint32_t> spirv)
    {
        constexpr uint32_t magic = 0x07230203u;
        constexpr uint32_t version_1_3 = 0x00010300u;
        constexpr uint32_t op_entry_point = 15;
        constexpr uint32_t op_type_pointer = 32;
        constexpr uint32_t op_variable = 59;
        constexpr uint32_t op_decorate = 71;
        constexpr uint32_t decoration_built_in = 11;
        constexpr uint32_t built_in_point_size = 1;
        constexpr uint32_t built_in_point_coord = 16;
        constexpr uint32_t storage_input = 1;
        constexpr uint32_t storage_output = 3;
        constexpr uint32_t storage_private = 6;
        constexpr size_t header_words = 5;
        std::vector<uint32_t> unchanged(spirv.begin(), spirv.end());
        if (unchanged.size() < header_words || unchanged[0] != magic)
        {
            return unchanged;
        }

        // One pass over the module to index it: every instruction's start, and
        // the point built-ins' variables.
        std::vector<size_t> starts;
        std::set<uint32_t> point_variables;
        for (size_t at = header_words; at < unchanged.size();)
        {
            const uint32_t count = unchanged[at] >> 16;
            if (count == 0 || at + count > unchanged.size())
            {
                return unchanged;
            }
            starts.push_back(at);
            if ((unchanged[at] & 0xFFFFu) == op_decorate && count >= 4 && unchanged[at + 2] == decoration_built_in &&
                (unchanged[at + 3] == built_in_point_size || unchanged[at + 3] == built_in_point_coord))
            {
                point_variables.insert(unchanged[at + 1]);
            }
            at += count;
        }
        // The pointer type of each point variable, which gets a private
        // twin.
        std::set<uint32_t> point_pointer_types;
        for (const size_t at : starts)
        {
            if ((unchanged[at] & 0xFFFFu) == op_variable && point_variables.contains(unchanged[at + 2]))
            {
                point_pointer_types.insert(unchanged[at + 1]);
            }
        }

        // How each storage image is used: one a module only writes, or only
        // reads, is decorated so (DXC decorates none), so Tint declares it
        // write or read rather than read_write, which WebGPU allows for few
        // formats.
        constexpr uint32_t op_type_image = 25;
        constexpr uint32_t op_load = 61;
        constexpr uint32_t op_image_texel_pointer = 60;
        constexpr uint32_t op_image_read = 98;
        constexpr uint32_t op_image_write = 99;
        constexpr uint32_t decoration_non_writable = 24;
        constexpr uint32_t decoration_non_readable = 25;
        std::set<uint32_t> storage_image_types;
        std::set<uint32_t> storage_image_pointers;
        std::set<uint32_t> storage_image_variables;
        std::set<std::pair<uint32_t, uint32_t>> existing_decorations;
        std::vector<std::pair<uint32_t, uint32_t>> loads; // loaded id, variable
        std::set<uint32_t> read_variables;
        std::set<uint32_t> written_variables;
        for (const size_t at : starts)
        {
            const uint32_t opcode = unchanged[at] & 0xFFFFu;
            const uint32_t count = unchanged[at] >> 16;
            if (opcode == op_type_image && count >= 9 && unchanged[at + 7] == 2)
            {
                storage_image_types.insert(unchanged[at + 1]);
            }
            else if (opcode == op_type_pointer && count >= 4 && storage_image_types.contains(unchanged[at + 3]))
            {
                storage_image_pointers.insert(unchanged[at + 1]);
            }
            else if (opcode == op_variable && count >= 4 && storage_image_pointers.contains(unchanged[at + 1]))
            {
                storage_image_variables.insert(unchanged[at + 2]);
            }
            else if (opcode == op_decorate && count >= 3)
            {
                existing_decorations.emplace(unchanged[at + 1], unchanged[at + 2]);
            }
            else if (opcode == op_load && count >= 4 && storage_image_variables.contains(unchanged[at + 3]))
            {
                loads.emplace_back(unchanged[at + 2], unchanged[at + 3]);
            }
            else if (opcode == op_image_texel_pointer && count >= 4 &&
                     storage_image_variables.contains(unchanged[at + 3]))
            {
                // An atomic on a texel both reads and writes it.
                read_variables.insert(unchanged[at + 3]);
                written_variables.insert(unchanged[at + 3]);
            }
            else if ((opcode == op_image_read || opcode == op_image_write) && count >= 3)
            {
                const uint32_t image = opcode == op_image_read ? unchanged[at + 3] : unchanged[at + 1];
                for (const auto& [loaded, variable] : loads)
                {
                    if (loaded == image)
                    {
                        (opcode == op_image_read ? read_variables : written_variables).insert(variable);
                    }
                }
            }
        }
        std::vector<uint32_t> access_decorations;
        for (const uint32_t variable : storage_image_variables)
        {
            if (!read_variables.contains(variable) && written_variables.contains(variable) &&
                !existing_decorations.contains({variable, decoration_non_readable}))
            {
                access_decorations.insert(access_decorations.end(),
                                          {(3u << 16) | op_decorate, variable, decoration_non_readable});
            }
            if (!written_variables.contains(variable) && read_variables.contains(variable) &&
                !existing_decorations.contains({variable, decoration_non_writable}))
            {
                access_decorations.insert(access_decorations.end(),
                                          {(3u << 16) | op_decorate, variable, decoration_non_writable});
            }
        }
        bool decorations_placed = access_decorations.empty();

        std::vector<uint32_t> out(unchanged.begin(), unchanged.begin() + header_words);
        uint32_t bound = out[3];
        std::vector<std::pair<uint32_t, uint32_t>> private_twins;
        std::set<uint32_t> other_variables;
        for (const size_t at : starts)
        {
            const uint32_t count = unchanged[at] >> 16;
            const uint32_t opcode = unchanged[at] & 0xFFFFu;
            std::vector<uint32_t> instruction(unchanged.begin() + static_cast<std::ptrdiff_t>(at),
                                              unchanged.begin() + static_cast<std::ptrdiff_t>(at + count));
            if (opcode == op_decorate && !decorations_placed)
            {
                out.insert(out.end(), access_decorations.begin(), access_decorations.end());
                decorations_placed = true;
            }
            if (opcode == op_decorate && point_variables.contains(instruction[1]) && count >= 3 &&
                instruction[2] == decoration_built_in)
            {
                // WebGPU has neither point size nor point coordinate: the
                // variable becomes private, and a point draws one pixel, as on
                // Direct3D 12.
                continue;
            }
            if (opcode == op_type_pointer && point_pointer_types.contains(instruction[1]))
            {
                out.insert(out.end(), instruction.begin(), instruction.end());
                const uint32_t twin = bound++;
                private_twins.emplace_back(instruction[1], twin);
                out.insert(out.end(), {(4u << 16) | op_type_pointer, twin, storage_private, instruction[3]});
                continue;
            }
            if (opcode == op_variable && point_variables.contains(instruction[2]))
            {
                for (const auto& [original, twin] : private_twins)
                {
                    if (original == instruction[1])
                    {
                        instruction[1] = twin;
                    }
                }
                instruction[3] = storage_private;
            }
            if (opcode == op_variable && instruction[3] != storage_input && instruction[3] != storage_output)
            {
                other_variables.insert(instruction[2]);
            }
            out.insert(out.end(), instruction.begin(), instruction.end());
        }
        out[3] = bound;
        if (out[1] <= version_1_3 && point_variables.empty() && access_decorations.empty())
        {
            return out;
        }

        // SPIR-V 1.3 lists an entry point's input and output variables
        // alone.
        std::vector<uint32_t> lowered(out.begin(), out.begin() + header_words);
        lowered[1] = std::min(lowered[1], version_1_3);
        for (size_t at = header_words; at < out.size();)
        {
            const uint32_t count = out[at] >> 16;
            if ((out[at] & 0xFFFFu) != op_entry_point)
            {
                lowered.insert(lowered.end(),
                               out.begin() + static_cast<std::ptrdiff_t>(at),
                               out.begin() + static_cast<std::ptrdiff_t>(at + count));
                at += count;
                continue;
            }
            // Execution model, entry id, then the name, a nul-terminated string
            // in whole words, then the interface ids.
            size_t name_end = at + 3;
            while (name_end < at + count)
            {
                const uint32_t word = out[name_end++];
                if ((word >> 24) == 0)
                {
                    break;
                }
            }
            std::vector<uint32_t> instruction(out.begin() + static_cast<std::ptrdiff_t>(at),
                                              out.begin() + static_cast<std::ptrdiff_t>(name_end));
            for (size_t id = name_end; id < at + count; ++id)
            {
                if (!other_variables.contains(out[id]))
                {
                    instruction.push_back(out[id]);
                }
            }
            instruction[0] = (static_cast<uint32_t>(instruction.size()) << 16) | op_entry_point;
            lowered.insert(lowered.end(), instruction.begin(), instruction.end());
            at += count;
        }
        return lowered;
    }

    std::vector<wgsl_binding> reflect_wgsl(std::string_view wgsl)
    {
        std::vector<wgsl_binding> bindings;
        for (const statement& entry : module_statements(wgsl))
        {
            const std::string_view text = entry.text;
            const std::size_t var = find_var(text);
            if (var == std::string_view::npos)
            {
                continue;
            }
            const std::string_view attributes = text.substr(0, var);
            const std::optional<uint32_t> group = attribute_value(attributes, "group");
            const std::optional<uint32_t> binding = attribute_value(attributes, "binding");
            if (!group.has_value() || !binding.has_value())
            {
                continue;
            }
            std::size_t cursor = var + 3;
            while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor])) != 0)
            {
                ++cursor;
            }
            std::vector<std::string> space;
            if (cursor < text.size() && text[cursor] == '<')
            {
                space = template_arguments(text, cursor, cursor);
            }
            const std::size_t colon = text.find(':', cursor);
            if (colon == std::string_view::npos)
            {
                continue;
            }
            wgsl_binding out{};
            out.group = *group;
            out.binding = *binding;
            if (describe(trim(text.substr(colon + 1)), space, out))
            {
                bindings.push_back(std::move(out));
            }
        }
        return bindings;
    }

    bool
    bind_push_constants(std::string_view wgsl, uint32_t group, uint32_t binding, std::string& out, std::string& error)
    {
        out.clear();
        error.clear();
        // The edits, as (begin, end, replacement) over the source, in order.
        struct edit
        {
            std::size_t begin;
            std::size_t end;
            std::string replacement;
        };
        std::vector<edit> edits;
        bool found = false;
        for (const statement& entry : module_statements(wgsl))
        {
            const std::string_view text = entry.text;
            const std::string_view source = wgsl.substr(entry.begin, entry.end - entry.begin);
            for (const std::string_view item :
                 {std::string_view{"immediate_address_space"}, std::string_view{"chromium_experimental_immediate"}})
            {
                const std::string kept = without_directive_item(text, item);
                if (kept != text)
                {
                    edits.push_back(edit{entry.begin, entry.end, kept.empty() ? std::string{} : kept + ";"});
                    break;
                }
            }
            const std::size_t var = find_var(text);
            if (var == std::string_view::npos)
            {
                continue;
            }
            std::size_t cursor = var + 3;
            while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor])) != 0)
            {
                ++cursor;
            }
            if (cursor < text.size() && text[cursor] == '<')
            {
                std::size_t close = 0;
                const std::vector<std::string> space = template_arguments(text, cursor, close);
                if (space.size() == 1 && space[0] == "immediate")
                {
                    if (found)
                    {
                        error = "the module declares more than one var<immediate>";
                        return false;
                    }
                    found = true;
                    // The declaration's text after the address space (its name
                    // and type), as written in the source.
                    const std::size_t keyword = source.find("var");
                    const std::size_t open = source.find('<', keyword);
                    const std::size_t after = source.find('>', open);
                    edits.push_back(edit{entry.begin,
                                         entry.end,
                                         "@group(" + std::to_string(group) + ") @binding(" + std::to_string(binding) +
                                             ") var<uniform>" + std::string{source.substr(after + 1)}});
                    continue;
                }
            }
            const std::string_view attributes = text.substr(0, var);
            if (attribute_value(attributes, "group") == group && attribute_value(attributes, "binding") == binding)
            {
                error = "the module already declares a resource at @group(" + std::to_string(group) + ") @binding(" +
                        std::to_string(binding) + ")";
                return false;
            }
        }
        std::size_t copied = 0;
        for (const edit& change : edits)
        {
            out.append(wgsl.substr(copied, change.begin - copied));
            out += change.replacement;
            copied = change.end;
        }
        out.append(wgsl.substr(copied));
        return true;
    }

    std::vector<uint32_t> wgsl_words(std::string_view wgsl)
    {
        std::vector<uint32_t> words(wgsl.size() / sizeof(uint32_t) + 1, 0);
        if (!wgsl.empty())
        {
            std::memcpy(words.data(), wgsl.data(), wgsl.size());
        }
        return words;
    }

    std::string_view wgsl_text(std::span<const uint32_t> words)
    {
        constexpr uint32_t spirv_magic = 0x07230203;
        if (words.empty() || words[0] == spirv_magic)
        {
            return {};
        }
        const char* text = reinterpret_cast<const char*>(words.data());
        const std::size_t size = words.size_bytes();
        const void* end = std::memchr(text, 0, size);
        return {text, end != nullptr ? static_cast<std::size_t>(static_cast<const char*>(end) - text) : size};
    }

#if !ALPHA_WITH_WEBGPU || defined(__EMSCRIPTEN__)
    std::optional<std::string> wgsl_from_spirv(std::span<const uint32_t> /*spirv*/, std::string& error)
    {
        error = "the build has no Tint to translate SPIR-V to WGSL with (no WebGPU backend, or the browser's)";
        return std::nullopt;
    }
#endif
} // namespace rendering_engine::gpu
