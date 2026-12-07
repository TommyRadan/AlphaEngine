// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_dxil_rewrite.hpp>

#include <cctype>
#include <cstddef>
#include <iterator>
#include <optional>
#include <vector>

namespace rendering_engine::gpu
{
    namespace
    {
        bool is_identifier_char(char c)
        {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
        }

        bool starts_with_ignoring_case(std::string_view text, std::string_view prefix)
        {
            if (text.size() < prefix.size())
            {
                return false;
            }
            for (size_t i = 0; i < prefix.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(text[i])) !=
                    std::tolower(static_cast<unsigned char>(prefix[i])))
                {
                    return false;
                }
            }
            return true;
        }

        // An integer expression of literals, + - * / and parentheses: what a
        // binding number is once the preprocessor has expanded its macros.
        class integer_expression
        {
        public:
            explicit integer_expression(std::string_view text) : m_text{text} {}

            std::optional<int64_t> evaluate()
            {
                const std::optional<int64_t> value = sum();
                skip_space();
                if (!value || m_at != m_text.size())
                {
                    return std::nullopt;
                }
                return value;
            }

        private:
            void skip_space()
            {
                while (m_at < m_text.size() && std::isspace(static_cast<unsigned char>(m_text[m_at])) != 0)
                {
                    ++m_at;
                }
            }

            std::optional<int64_t> sum()
            {
                std::optional<int64_t> value = product();
                while (value)
                {
                    skip_space();
                    if (m_at < m_text.size() && (m_text[m_at] == '+' || m_text[m_at] == '-'))
                    {
                        const char op = m_text[m_at++];
                        const std::optional<int64_t> rhs = product();
                        if (!rhs)
                        {
                            return std::nullopt;
                        }
                        value = op == '+' ? *value + *rhs : *value - *rhs;
                        continue;
                    }
                    break;
                }
                return value;
            }

            std::optional<int64_t> product()
            {
                std::optional<int64_t> value = factor();
                while (value)
                {
                    skip_space();
                    if (m_at < m_text.size() && (m_text[m_at] == '*' || m_text[m_at] == '/'))
                    {
                        const char op = m_text[m_at++];
                        const std::optional<int64_t> rhs = factor();
                        if (!rhs || (op == '/' && *rhs == 0))
                        {
                            return std::nullopt;
                        }
                        value = op == '*' ? *value * *rhs : *value / *rhs;
                        continue;
                    }
                    break;
                }
                return value;
            }

            std::optional<int64_t> factor()
            {
                skip_space();
                if (m_at >= m_text.size())
                {
                    return std::nullopt;
                }
                if (m_text[m_at] == '(')
                {
                    ++m_at;
                    const std::optional<int64_t> value = sum();
                    skip_space();
                    if (!value || m_at >= m_text.size() || m_text[m_at] != ')')
                    {
                        return std::nullopt;
                    }
                    ++m_at;
                    return value;
                }
                if (std::isdigit(static_cast<unsigned char>(m_text[m_at])) == 0)
                {
                    return std::nullopt;
                }
                int64_t value = 0;
                while (m_at < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_at])) != 0)
                {
                    value = value * 10 + (m_text[m_at] - '0');
                    ++m_at;
                }
                // An unsigned suffix.
                while (m_at < m_text.size() && (m_text[m_at] == 'u' || m_text[m_at] == 'U'))
                {
                    ++m_at;
                }
                return value;
            }

            std::string_view m_text;
            size_t m_at{0};
        };

        struct attribute
        {
            std::string_view name;
            std::string_view arguments;
        };

        // Reads one [[vk::name(arguments)]] at @p at; returns the position
        // after it, or npos when @p at does not start one.
        size_t read_attribute(std::string_view text, size_t at, attribute& out)
        {
            if (text.compare(at, 2, "[[") != 0)
            {
                return std::string_view::npos;
            }
            size_t i = at + 2;
            while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0)
            {
                ++i;
            }
            if (text.compare(i, 4, "vk::") != 0)
            {
                return std::string_view::npos;
            }
            i += 4;
            const size_t name_start = i;
            while (i < text.size() && is_identifier_char(text[i]))
            {
                ++i;
            }
            out.name = text.substr(name_start, i - name_start);
            out.arguments = {};
            if (i < text.size() && text[i] == '(')
            {
                int depth = 0;
                const size_t open = i;
                bool in_string = false;
                for (; i < text.size(); ++i)
                {
                    const char c = text[i];
                    if (in_string)
                    {
                        in_string = c != '"';
                        continue;
                    }
                    if (c == '"')
                    {
                        in_string = true;
                    }
                    else if (c == '(')
                    {
                        ++depth;
                    }
                    else if (c == ')' && --depth == 0)
                    {
                        break;
                    }
                }
                if (i >= text.size())
                {
                    return std::string_view::npos;
                }
                out.arguments = text.substr(open + 1, i - open - 1);
                ++i;
            }
            while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0)
            {
                ++i;
            }
            if (text.compare(i, 2, "]]") != 0)
            {
                return std::string_view::npos;
            }
            return i + 2;
        }

        // The resource type of @p declaration, past its qualifiers.
        std::string_view resource_type(std::string_view declaration)
        {
            size_t i = 0;
            std::string_view type;
            while (i < declaration.size())
            {
                while (i < declaration.size() && !is_identifier_char(declaration[i]))
                {
                    ++i;
                }
                const size_t start = i;
                while (i < declaration.size() && is_identifier_char(declaration[i]))
                {
                    ++i;
                }
                type = declaration.substr(start, i - start);
                if (type != "globallycoherent" && type != "uniform")
                {
                    break;
                }
            }
            return type;
        }

        // The register class of a resource declared as @p declaration.
        char register_class(std::string_view declaration)
        {
            const std::string_view type = resource_type(declaration);
            if (type == "ConstantBuffer" || type == "cbuffer")
            {
                return 'b';
            }
            if (type == "SamplerState" || type == "SamplerComparisonState")
            {
                return 's';
            }
            if (type.substr(0, 2) == "RW" || type.substr(0, 17) == "RasterizerOrdered" ||
                type == "AppendStructuredBuffer" || type == "ConsumeStructuredBuffer")
            {
                return 'u';
            }
            return 't';
        }

        void replace_word_ignoring_case(std::string& text, std::string_view word, std::string_view with)
        {
            size_t at = 0;
            while (at < text.size())
            {
                if (starts_with_ignoring_case(std::string_view{text}.substr(at), word) &&
                    (at == 0 || !is_identifier_char(text[at - 1])) &&
                    (at + word.size() >= text.size() || !is_identifier_char(text[at + word.size()])))
                {
                    text.replace(at, word.size(), with);
                    at += with.size();
                    continue;
                }
                ++at;
            }
        }
    } // namespace

    bool dxil_needs_ray_query(std::string_view source)
    {
        for (const std::string_view word :
             {std::string_view{"RayQuery"}, std::string_view{"RaytracingAccelerationStructure"}})
        {
            for (size_t at = source.find(word); at != std::string_view::npos; at = source.find(word, at + 1))
            {
                const size_t end = at + word.size();
                if ((at == 0 || !is_identifier_char(source[at - 1])) &&
                    (end >= source.size() || !is_identifier_char(source[end])))
                {
                    return true;
                }
            }
        }
        return false;
    }

    int32_t dxil_bindless_space_of(std::string_view type)
    {
        constexpr std::string_view types[] = {
            "Texture2D", "Texture2DArray", "TextureCube", "Texture3D", "SamplerState"};
        for (size_t i = 0; i < std::size(types); ++i)
        {
            if (type == types[i])
            {
                return static_cast<int32_t>(dxil_bindless_space + i);
            }
        }
        return -1;
    }

    dxil_rewrite_result rewrite_for_dxil(std::string_view preprocessed, shader_stage stage)
    {
        dxil_rewrite_result result;
        std::string& out = result.source;
        std::vector<std::string> point_coord_names;
        out.reserve(preprocessed.size() + preprocessed.size() / 16);
        size_t at = 0;
        while (at < preprocessed.size())
        {
            const size_t found = preprocessed.find("[[", at);
            if (found == std::string_view::npos)
            {
                out.append(preprocessed.substr(at));
                break;
            }
            attribute first{};
            size_t next = read_attribute(preprocessed, found, first);
            if (next == std::string_view::npos)
            {
                out.append(preprocessed.substr(at, found + 2 - at));
                at = found + 2;
                continue;
            }
            out.append(preprocessed.substr(at, found - at));

            // The run of attributes in front of one declaration.
            std::vector<attribute> run{first};
            while (true)
            {
                size_t i = next;
                while (i < preprocessed.size() && std::isspace(static_cast<unsigned char>(preprocessed[i])) != 0)
                {
                    ++i;
                }
                attribute more{};
                const size_t after = read_attribute(preprocessed, i, more);
                if (after == std::string_view::npos)
                {
                    break;
                }
                run.push_back(more);
                next = after;
            }
            at = next;

            std::optional<std::string> reg;
            std::optional<int64_t> location;
            bool point_coord = false;
            for (const attribute& a : run)
            {
                if (a.name == "ext_decorate")
                {
                    // Decoration 11 (BuiltIn) 16 (PointCoord).
                    std::string arguments;
                    for (const char c : a.arguments)
                    {
                        if (std::isspace(static_cast<unsigned char>(c)) == 0)
                        {
                            arguments.push_back(c);
                        }
                    }
                    point_coord = arguments == "11,16";
                }
                if (a.name == "binding")
                {
                    const size_t comma = a.arguments.find(',');
                    const std::optional<int64_t> binding = integer_expression{a.arguments.substr(0, comma)}.evaluate();
                    const std::optional<int64_t> group =
                        comma == std::string_view::npos ? std::optional<int64_t>{0}
                                                        : integer_expression{a.arguments.substr(comma + 1)}.evaluate();
                    if (!binding || !group)
                    {
                        result.error =
                            "the binding of [[vk::binding(" + std::string{a.arguments} + ")]] is not a number";
                        continue;
                    }
                    reg = std::to_string(*binding) + ", space" + std::to_string(*group);
                }
                else if (a.name == "push_constant")
                {
                    reg = "0, space" + std::to_string(dxil_push_constant_space);
                }
                else if (a.name == "location")
                {
                    location = integer_expression{a.arguments}.evaluate();
                    if (!location)
                    {
                        result.error =
                            "the location of [[vk::location(" + std::string{a.arguments} + ")]] is not a number";
                    }
                }
            }

            if (reg)
            {
                // The declaration runs to its ';' (or a cbuffer's '{'): the
                // register goes in front of it.
                size_t end = at;
                while (end < preprocessed.size() && preprocessed[end] != ';' && preprocessed[end] != '{')
                {
                    ++end;
                }
                const std::string_view declaration = preprocessed.substr(at, end - at);
                size_t trimmed = declaration.size();
                while (trimmed > 0 && std::isspace(static_cast<unsigned char>(declaration[trimmed - 1])) != 0)
                {
                    --trimmed;
                }
                const char kind = register_class(declaration);
                if (trimmed >= 2 && declaration.substr(trimmed - 2, 2) == "[]")
                {
                    const int32_t space = dxil_bindless_space_of(resource_type(declaration));
                    if (space < 0)
                    {
                        result.error = "an unbounded array of " + std::string{resource_type(declaration)} +
                                       " has no register space for DXIL";
                    }
                    reg = "0, space" + std::to_string(space);
                }
                out.append(declaration.substr(0, trimmed));
                out.append(" : register(");
                out.push_back(kind);
                out.append(*reg);
                out.append(")");
                out.append(declaration.substr(trimmed));
                at = end;
                continue;
            }
            if (point_coord)
            {
                // A fragment parameter Vulkan fills with the position in a
                // point sprite. Direct3D 12 draws a point as one pixel, so
                // the parameter goes, with the comma before it, and its name
                // stands for the pixel's centre.
                size_t end = at;
                int depth = 0;
                while (end < preprocessed.size() &&
                       !(depth == 0 && (preprocessed[end] == ',' || preprocessed[end] == ')')))
                {
                    depth += preprocessed[end] == '(' ? 1 : preprocessed[end] == ')' ? -1 : 0;
                    ++end;
                }
                const std::string_view parameter = preprocessed.substr(at, end - at);
                const size_t colon = parameter.find(':');
                std::string_view declaration = parameter.substr(0, colon);
                while (!declaration.empty() && std::isspace(static_cast<unsigned char>(declaration.back())) != 0)
                {
                    declaration.remove_suffix(1);
                }
                size_t name_start = declaration.size();
                while (name_start > 0 && is_identifier_char(declaration[name_start - 1]))
                {
                    --name_start;
                }
                const std::string name{declaration.substr(name_start)};
                size_t trimmed = out.size();
                while (trimmed > 0 && std::isspace(static_cast<unsigned char>(out[trimmed - 1])) != 0)
                {
                    --trimmed;
                }
                if (trimmed > 0 && out[trimmed - 1] == ',')
                {
                    out.resize(trimmed - 1);
                }
                point_coord_names.push_back(name);
                at = end;
                continue;
            }
            if (location)
            {
                // The semantic after the declaration's ':', unless it is a
                // system value.
                size_t colon = at;
                while (colon < preprocessed.size() && preprocessed[colon] != ':' && preprocessed[colon] != ';' &&
                       preprocessed[colon] != ',' && preprocessed[colon] != ')')
                {
                    ++colon;
                }
                if (colon < preprocessed.size() && preprocessed[colon] == ':')
                {
                    size_t name = colon + 1;
                    while (name < preprocessed.size() &&
                           std::isspace(static_cast<unsigned char>(preprocessed[name])) != 0)
                    {
                        ++name;
                    }
                    size_t name_end = name;
                    while (name_end < preprocessed.size() && is_identifier_char(preprocessed[name_end]))
                    {
                        ++name_end;
                    }
                    const std::string_view semantic = preprocessed.substr(name, name_end - name);
                    if (!semantic.empty() && !starts_with_ignoring_case(semantic, "SV_"))
                    {
                        out.append(preprocessed.substr(at, name - at));
                        out.append("LOC");
                        out.append(std::to_string(*location));
                        at = name_end;
                    }
                }
            }
        }

        if (stage == shader_stage::vertex)
        {
            replace_word_ignoring_case(out, "SV_InstanceID", dxil_instance_index_semantic);
        }
        std::string defines;
        for (const std::string& name : point_coord_names)
        {
            defines += "#define " + name + " float2(0.5, 0.5)\n";
        }
        if (!defines.empty())
        {
            out.insert(0, defines);
        }
        return result;
    }
} // namespace rendering_engine::gpu
