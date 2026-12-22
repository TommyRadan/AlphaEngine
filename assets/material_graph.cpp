// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/material_graph.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        // A graph larger than this is refused, which also bounds the depth
        // of the recursion that walks it.
        constexpr std::size_t max_nodes = 1024;

        // The longest surface function a graph generates. Each node is
        // written once, so a graph within max_nodes stays far below it; it
        // bounds what a shader compile is handed should that not hold.
        constexpr std::size_t max_body_size = std::size_t{1} << 20;

        enum class node_type : uint8_t
        {
            uv,
            world_position,
            world_normal,
            view_direction,
            camera_position,
            time,
            instance_tint,
            light_direction,
            iris_uv,
            constant,
            parameter,
            texture,
            add,
            subtract,
            multiply,
            divide,
            minimum,
            maximum,
            power,
            dot,
            cross,
            lerp,
            clamp,
            one_minus,
            negate,
            saturate,
            abs,
            sqrt,
            floor,
            frac,
            sin,
            cos,
            normalize,
            length,
            combine,
            keyword_switch,
            normal_map,
        };

        // How a node's value is worked out of its inputs.
        enum class node_shape : uint8_t
        {
            source,     // no inputs: a fragment input, a constant, a parameter
            texture,    // uv or direction
            binary,     // a, b, of one width or one a scalar
            dot,        // a, b, of one width, to a scalar
            cross,      // a, b, float3
            lerp,       // a, b, t
            clamp,      // x, min, max
            unary,      // x
            vector,     // x, a vector (normalize)
            length,     // x, to a scalar
            combine,    // x, y, z, w scalars, to a vector
            select,     // keyword_switch: on, off
            normal_map, // normal, float3
        };

        struct node_kind
        {
            std::string_view name;
            node_type type;
            node_shape shape;
            // The HLSL operator or function, where the shape takes one.
            std::string_view hlsl;
        };

        constexpr node_kind node_kinds[] = {
            {"uv", node_type::uv, node_shape::source, ""},
            {"world_position", node_type::world_position, node_shape::source, ""},
            {"world_normal", node_type::world_normal, node_shape::source, ""},
            {"view_direction", node_type::view_direction, node_shape::source, ""},
            {"camera_position", node_type::camera_position, node_shape::source, ""},
            {"time", node_type::time, node_shape::source, ""},
            {"instance_tint", node_type::instance_tint, node_shape::source, ""},
            {"light_direction", node_type::light_direction, node_shape::source, ""},
            {"iris_uv", node_type::iris_uv, node_shape::source, ""},
            {"constant", node_type::constant, node_shape::source, ""},
            {"parameter", node_type::parameter, node_shape::source, ""},
            {"texture", node_type::texture, node_shape::texture, ""},
            {"add", node_type::add, node_shape::binary, "+"},
            {"subtract", node_type::subtract, node_shape::binary, "-"},
            {"multiply", node_type::multiply, node_shape::binary, "*"},
            {"divide", node_type::divide, node_shape::binary, "/"},
            {"min", node_type::minimum, node_shape::binary, "min"},
            {"max", node_type::maximum, node_shape::binary, "max"},
            {"power", node_type::power, node_shape::binary, "pow"},
            {"dot", node_type::dot, node_shape::dot, "dot"},
            {"cross", node_type::cross, node_shape::cross, "cross"},
            {"lerp", node_type::lerp, node_shape::lerp, "lerp"},
            {"clamp", node_type::clamp, node_shape::clamp, "clamp"},
            {"one_minus", node_type::one_minus, node_shape::unary, ""},
            {"negate", node_type::negate, node_shape::unary, ""},
            {"saturate", node_type::saturate, node_shape::unary, "saturate"},
            {"abs", node_type::abs, node_shape::unary, "abs"},
            {"sqrt", node_type::sqrt, node_shape::unary, "sqrt"},
            {"floor", node_type::floor, node_shape::unary, "floor"},
            {"frac", node_type::frac, node_shape::unary, "frac"},
            {"sin", node_type::sin, node_shape::unary, "sin"},
            {"cos", node_type::cos, node_shape::unary, "cos"},
            {"normalize", node_type::normalize, node_shape::vector, "normalize"},
            {"length", node_type::length, node_shape::length, "length"},
            {"combine", node_type::combine, node_shape::combine, ""},
            {"keyword_switch", node_type::keyword_switch, node_shape::select, ""},
            {"normal_map", node_type::normal_map, node_shape::normal_map, ""},
        };

        // The inputs a shape takes, in the order its HLSL takes them, and
        // how many of them lead as required.
        struct shape_inputs
        {
            std::array<std::string_view, 4> names;
            std::size_t count;
            std::size_t required;
        };

        shape_inputs inputs_of(node_shape shape)
        {
            switch (shape)
            {
            case node_shape::source:
                return {{}, 0, 0};
            case node_shape::texture:
                return {{"uv", "direction"}, 2, 0};
            case node_shape::binary:
            case node_shape::dot:
            case node_shape::cross:
                return {{"a", "b"}, 2, 2};
            case node_shape::lerp:
                return {{"a", "b", "t"}, 3, 3};
            case node_shape::clamp:
                return {{"x", "min", "max"}, 3, 3};
            case node_shape::unary:
            case node_shape::vector:
            case node_shape::length:
                return {{"x"}, 1, 1};
            case node_shape::combine:
                return {{"x", "y", "z", "w"}, 4, 2};
            case node_shape::select:
                return {{"on", "off"}, 2, 2};
            case node_shape::normal_map:
                return {{"normal"}, 1, 1};
            }
            return {{}, 0, 0};
        }

        // An input or an output: a node's value, or a literal.
        struct value_ref
        {
            bool connected{false};
            // A node's value: its index and the swizzle after the dot.
            std::size_t node{0};
            std::string swizzle;
            // A literal.
            std::array<float, 4> literal{};
            unsigned int literal_components{0};
        };

        struct graph_node
        {
            std::string id;
            const node_kind* kind{nullptr};
            // The inputs, by their place in the shape's list.
            std::array<value_ref, 4> inputs{};
            // parameter: its name, width and default; constant: its value.
            std::string name;
            unsigned int components{0};
            std::array<float, 4> value{};
            // texture: whether it is a cube; texture, keyword_switch: the keyword.
            bool cube{false};
            std::string keyword;
        };

        struct output_slot
        {
            std::string_view name;
            // The member of graph_surface it writes, and its width.
            std::string_view member;
            unsigned int components;
        };

        constexpr output_slot output_slots[] = {
            {"base_color", "base_color", 3},
            {"opacity", "opacity", 1},
            {"metalness", "metalness", 1},
            {"roughness", "roughness", 1},
            {"normal", "normal", 3},
            {"emissive", "emissive", 3},
            {"occlusion", "occlusion", 1},
            {"alpha_cutoff", "alpha_cutoff", 1},
            {"iris_color", "iris_color", 3},
            {"pupil_size", "pupil_size", 1},
            {"light", "light", 3},
        };

        // Whether the output @p name is one a graph of the shading model has:
        // the eye's shades its sclera with the base colour, the roughness,
        // the emission and the occlusion and its iris with its own two, and
        // has no opacity, metalness, normal or cutoff of its own; a standard
        // surface has every output but the eye's.
        bool output_in_model(std::string_view name, bool eye)
        {
            if (name == "iris_color" || name == "pupil_size")
            {
                return eye;
            }
            if (name == "opacity" || name == "metalness" || name == "normal" || name == "alpha_cutoff")
            {
                return !eye;
            }
            return true;
        }

        // The place of the light function's output among output_slots.
        constexpr std::size_t light_output = std::size(output_slots) - 1;

        struct parsed_graph
        {
            std::string name;
            bool alpha_test{false};
            // Whether the graph is a light function (its domain).
            bool light_function{false};
            // Whether the surface is shaded as an eye (its shading_model).
            bool eye{false};
            std::vector<graph_node> nodes;
            std::array<value_ref, std::size(output_slots)> outputs{};
        };

        // The same rules as rendering_engine::valid_material_identifier: an
        // identifier of at most 64 characters, none of the prefixes the
        // engine and the compilers keep and no double underscore.
        bool valid_identifier(std::string_view name)
        {
            if (name.empty() || name.size() > 64)
            {
                return false;
            }
            const auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
            const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
            if (!is_alpha(name.front()) ||
                !std::all_of(name.begin(), name.end(), [&](char c) { return is_alpha(c) || is_digit(c); }))
            {
                return false;
            }
            return !name.starts_with("gl_") && !name.starts_with("ae_") && !name.starts_with("AE_") &&
                   name.find("__") == std::string_view::npos;
        }

        // The HLSL keywords, reserved words and object types, which no
        // declaration may be named.
        constexpr auto hlsl_reserved = std::to_array<std::string_view>({
            "AppendStructuredBuffer",
            "BlendState",
            "Buffer",
            "ByteAddressBuffer",
            "CompileShader",
            "ComputeShader",
            "ConstantBuffer",
            "ConsumeStructuredBuffer",
            "DepthStencilState",
            "DepthStencilView",
            "DomainShader",
            "FALSE",
            "GeometryShader",
            "HullShader",
            "InputPatch",
            "LineStream",
            "NULL",
            "OutputPatch",
            "PixelShader",
            "PointStream",
            "RWBuffer",
            "RWByteAddressBuffer",
            "RWStructuredBuffer",
            "RWTexture1D",
            "RWTexture1DArray",
            "RWTexture2D",
            "RWTexture2DArray",
            "RWTexture3D",
            "RasterizerOrderedBuffer",
            "RasterizerOrderedByteAddressBuffer",
            "RasterizerOrderedStructuredBuffer",
            "RasterizerOrderedTexture1D",
            "RasterizerOrderedTexture1DArray",
            "RasterizerOrderedTexture2D",
            "RasterizerOrderedTexture2DArray",
            "RasterizerOrderedTexture3D",
            "RasterizerState",
            "RenderTargetView",
            "SamplerComparisonState",
            "SamplerState",
            "StructuredBuffer",
            "TRUE",
            "Texture1D",
            "Texture1DArray",
            "Texture2D",
            "Texture2DArray",
            "Texture2DMS",
            "Texture2DMSArray",
            "Texture3D",
            "TextureBuffer",
            "TextureCube",
            "TextureCubeArray",
            "TriangleStream",
            "VertexShader",
            "asm",
            "asm_fragment",
            "auto",
            "break",
            "case",
            "catch",
            "cbuffer",
            "centroid",
            "char",
            "class",
            "column_major",
            "compile",
            "compile_fragment",
            "const",
            "const_cast",
            "continue",
            "default",
            "delete",
            "discard",
            "do",
            "dynamic_cast",
            "else",
            "enum",
            "explicit",
            "export",
            "extern",
            "false",
            "for",
            "friend",
            "fxgroup",
            "globallycoherent",
            "goto",
            "groupshared",
            "if",
            "in",
            "indices",
            "inline",
            "inout",
            "interface",
            "line",
            "lineadj",
            "linear",
            "long",
            "matrix",
            "mutable",
            "namespace",
            "new",
            "nointerpolation",
            "noperspective",
            "operator",
            "out",
            "packoffset",
            "pass",
            "payload",
            "pixelfragment",
            "point",
            "precise",
            "primitives",
            "private",
            "protected",
            "public",
            "register",
            "reinterpret_cast",
            "return",
            "row_major",
            "sample",
            "sampler",
            "sampler1D",
            "sampler2D",
            "sampler3D",
            "samplerCUBE",
            "sampler_state",
            "shared",
            "short",
            "signed",
            "sizeof",
            "snorm",
            "stateblock",
            "stateblock_state",
            "static",
            "static_cast",
            "string",
            "struct",
            "switch",
            "tbuffer",
            "technique",
            "technique10",
            "technique11",
            "template",
            "texture",
            "texture1D",
            "texture2D",
            "texture3D",
            "textureCUBE",
            "this",
            "throw",
            "triangle",
            "triangleadj",
            "true",
            "try",
            "typedef",
            "typename",
            "uniform",
            "union",
            "unorm",
            "unsigned",
            "using",
            "vector",
            "vertexfragment",
            "vertices",
            "virtual",
            "void",
            "volatile",
            "while",
        });

        // The scalar types, which name their vectors and matrices with a
        // width (float3, int2x2) after them.
        constexpr auto hlsl_scalar_types = std::to_array<std::string_view>({
            "bool",       "int",        "uint",     "dword",    "half",      "float",     "double",
            "min16float", "min10float", "min16int", "min12int", "min16uint", "int16_t",   "uint16_t",
            "int32_t",    "uint32_t",   "int64_t",  "uint64_t", "float16_t", "float32_t", "float64_t",
        });

        // The macros the shader a graph generates is built on
        // (include/material_graph.hlsli and what it includes) that lack the
        // engine's prefixes; a declaration of one of these names would be
        // replaced by its expansion. The binding table's are BINDING_*.
        constexpr auto generated_shader_macros = std::to_array<std::string_view>({
            "BAKED_LIGHTING_COORD",
            "BAKED_LIGHTING_VARYING",
            "BAKED_LIGHTING_VERTEX_INPUT",
            "DECAL_MAP_ALBEDO",
            "DECAL_MAP_NORMAL",
            "DECAL_MAP_SURFACE",
            "SHADOW_MAX_CASCADES",
            "SHADOW_MAX_PCF_TAPS",
            "baked_lighting_vertex",
            "brdfLut",
            "brdfLut_sampler",
            "irradianceMap",
            "irradianceMap_sampler",
            "material_param",
            "material_sampler",
            "material_texture_2d",
            "material_texture_cube",
            "prefilteredMap",
            "prefilteredMap_sampler",
        });

        // The other names in upper snake case the shader a graph generates
        // is built on uses (its locals, constants, semantics and the
        // symbols it tests), which a keyword, defined as a macro, would
        // replace or switch.
        constexpr auto generated_shader_upper_names = std::to_array<std::string_view>({
            "AERIAL_PERSPECTIVE_ESTIMATE_REACH",
            "AERIAL_PERSPECTIVE_FAR_SLICES",
            "AERIAL_PERSPECTIVE_NEAR_SLICES",
            "AERIAL_PERSPECTIVE_SIZE",
            "AERIAL_PERSPECTIVE_SLICES",
            "AERIAL_PERSPECTIVE_SLICE_STEPS",
            "AMBIENT_OCCLUSION_DEPTH_TOLERANCE",
            "B",
            "BAKED_LEVELS",
            "BLENDINDICES",
            "BLENDWEIGHT",
            "CAMERA_POSITION",
            "DEPTH_FAR",
            "DEPTH_MIN_W",
            "DEPTH_NEAR",
            "DRAW_FLAG_LIGHTMAPPED",
            "F",
            "F0",
            "G",
            "H",
            "INSTANCE_BLEND_CLIP",
            "INSTANCE_BOUNDS_MAX",
            "INSTANCE_BOUNDS_MIN",
            "INSTANCE_CLIP",
            "INSTANCE_MODEL0",
            "INSTANCE_MODEL1",
            "INSTANCE_MODEL2",
            "INSTANCE_MODEL3",
            "INSTANCE_TINT",
            "L",
            "LIGHT_CLUSTERS_WRITE",
            "LIGHT_FUNCTION_DIRECTIONAL",
            "LIGHT_FUNCTION_POINT",
            "LIGHT_FUNCTION_SIZE",
            "LIGHT_FUNCTION_SPOT",
            "LIGHT_PROFILE_HEIGHT",
            "LIGHT_PROFILE_PI",
            "LIGHT_PROFILE_WIDTH",
            "MAX_DIRECTIONAL",
            "MODEL_SCALE",
            "N",
            "NDF",
            "NORMAL",
            "OBJECT_AXIS_X",
            "OBJECT_AXIS_Y",
            "OBJECT_AXIS_Z",
            "OBJECT_ORIGIN",
            "PI",
            "POSITION",
            "R",
            "RAY_TRACED_SHADOW_DEPTH_TOLERANCE",
            "SSR_EDGE_FADE",
            "SSR_ROUGHNESS_FADE",
            "SSR_SELF_BIAS",
            "T",
            "TANGENT",
            "TEXCOORD0",
            "V",
            "WORLD_NORMAL",
            "WORLD_POSITION",
            "WORLD_TANGENT",
        });

        template<std::size_t Count>
        bool listed(const std::array<std::string_view, Count>& names, std::string_view name)
        {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        // A scalar type, or a vector or matrix of one: the type followed by
        // nothing, a width or a row and column count (float, float3, int2x2).
        bool is_hlsl_type(std::string_view name)
        {
            const auto is_width = [](char c) { return c >= '1' && c <= '4'; };
            for (const std::string_view type : hlsl_scalar_types)
            {
                if (!name.starts_with(type))
                {
                    continue;
                }
                const std::string_view rest = name.substr(type.size());
                if (rest.empty() || (rest.size() == 1 && is_width(rest[0])) ||
                    (rest.size() == 3 && is_width(rest[0]) && rest[1] == 'x' && is_width(rest[2])))
                {
                    return true;
                }
            }
            return false;
        }

        bool is_engine_keyword(std::string_view name)
        {
            return listed(material_graph_engine_keywords, name);
        }

        bool is_upper_snake(std::string_view name)
        {
            return !name.empty() && name.front() >= 'A' && name.front() <= 'Z' &&
                   std::all_of(name.begin(),
                               name.end(),
                               [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
        }

        bool is_environment_name(std::string_view name)
        {
            return name == material_graph_environment::parameter || name == material_graph_environment::irradiance ||
                   name == material_graph_environment::prefiltered || name == material_graph_environment::brdf_table;
        }

        std::string type_name(unsigned int components)
        {
            return components == 1 ? std::string{"float"} : "float" + std::to_string(components);
        }

        // The width a swizzle character addresses, 1 to 4, or 0 for none.
        unsigned int swizzle_component(char c)
        {
            switch (c)
            {
            case 'x':
            case 'r':
                return 1;
            case 'y':
            case 'g':
                return 2;
            case 'z':
            case 'b':
                return 3;
            case 'w':
            case 'a':
                return 4;
            default:
                return 0;
            }
        }

        // A literal as HLSL reads it: the shortest text that reads back as
        // the same float, always with a decimal point or an exponent, and a
        // negative one in parentheses.
        std::string float_literal(float value)
        {
            std::array<char, 64> buffer{};
            const std::to_chars_result result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
            std::string text{buffer.data(), result.ptr};
            if (text.find_first_of(".e") == std::string::npos)
            {
                text += ".0";
            }
            return value < 0.0f ? "(" + text + ")" : text;
        }

        std::string vector_literal(const std::array<float, 4>& values, unsigned int components)
        {
            if (components == 1)
            {
                return float_literal(values[0]);
            }
            std::string text = type_name(components) + "(";
            for (unsigned int i = 0; i < components; ++i)
            {
                text += (i == 0 ? "" : ", ") + float_literal(values[i]);
            }
            return text + ")";
        }

        // A JSON literal: a number, or an array of two to four numbers.
        bool read_literal(const json& value, std::array<float, 4>& out, unsigned int& components)
        {
            const auto read_number = [](const json& number, float& into)
            {
                if (!number.is_number())
                {
                    return false;
                }
                // A double outside float's range has no float to convert
                // to, so it is refused before the conversion.
                const double read = number.get<double>();
                if (!std::isfinite(read) || std::abs(read) > static_cast<double>(std::numeric_limits<float>::max()))
                {
                    return false;
                }
                into = static_cast<float>(read);
                return true;
            };
            out = {};
            if (value.is_number())
            {
                components = 1;
                return read_number(value, out[0]);
            }
            if (!value.is_array() || value.size() < 2 || value.size() > 4)
            {
                return false;
            }
            components = static_cast<unsigned int>(value.size());
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                if (!read_number(value[i], out[i]))
                {
                    return false;
                }
            }
            return true;
        }

        const node_kind* find_kind(std::string_view name)
        {
            for (const node_kind& kind : node_kinds)
            {
                if (kind.name == name)
                {
                    return &kind;
                }
            }
            return nullptr;
        }

        bool read_string(const json& object, std::string_view key, std::string& out)
        {
            const auto found = object.find(key);
            if (found == object.end() || !found->is_string())
            {
                return false;
            }
            out = found->get<std::string>();
            return true;
        }

        // Reads a value reference from @p value, resolving node ids through
        // @p ids; @p where names it in an error.
        bool read_ref(const json& value,
                      const std::map<std::string, std::size_t, std::less<>>& ids,
                      const std::string& where,
                      value_ref& out,
                      std::string& error)
        {
            out = {};
            if (value.is_string())
            {
                const std::string text = value.get<std::string>();
                const std::size_t dot = text.find('.');
                const std::string id = text.substr(0, dot);
                const auto found = ids.find(id);
                if (found == ids.end())
                {
                    error = where + " names the node '" + id + "', which the graph does not have";
                    return false;
                }
                out.connected = true;
                out.node = found->second;
                if (dot != std::string::npos)
                {
                    out.swizzle = text.substr(dot + 1);
                    if (out.swizzle.empty() || out.swizzle.size() > 4 ||
                        !std::all_of(
                            out.swizzle.begin(), out.swizzle.end(), [](char c) { return swizzle_component(c) != 0; }))
                    {
                        error = where + " has the swizzle '" + out.swizzle + "', which is not 1 to 4 of xyzw or rgba";
                        return false;
                    }
                    // HLSL takes one set of names per swizzle.
                    const bool xyzw = out.swizzle.find_first_of("xyzw") != std::string::npos;
                    const bool rgba = out.swizzle.find_first_of("rgba") != std::string::npos;
                    if (xyzw && rgba)
                    {
                        error = where + " has the swizzle '" + out.swizzle + "', which mixes xyzw and rgba";
                        return false;
                    }
                }
                return true;
            }
            if (!read_literal(value, out.literal, out.literal_components))
            {
                error = where + " is neither a node nor a literal (a number, or an array of 2 to 4 numbers)";
                return false;
            }
            return true;
        }

        // "<where><what> '<name>'", the message that names @p name.
        std::string naming(const std::string& where, std::string_view what, std::string_view name)
        {
            std::string text = where;
            text += what;
            text += " '";
            text += name;
            text += '\'';
            return text;
        }

        bool check_keys(const json& object,
                        std::initializer_list<std::string_view> allowed,
                        const std::string& where,
                        std::string& error)
        {
            for (const auto& [key, value] : object.items())
            {
                if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                {
                    error = naming(where, " has the unknown field", key);
                    return false;
                }
            }
            return true;
        }

        // The fields a node of @p kind takes besides id, type, inputs and
        // editor, read into @p node.
        // A texture's or a keyword_switch's keyword.
        bool read_keyword(const json& object, const std::string& where, graph_node& node, std::string& error)
        {
            if (!read_string(object, "keyword", node.keyword) || !valid_identifier(node.keyword))
            {
                error = where + " has no valid keyword";
                return false;
            }
            if (!material_graph_valid_keyword(node.keyword))
            {
                error = where + " has the keyword '" + node.keyword +
                        "': a keyword is in upper snake case (USE_RUST) and no name the generated shader uses";
                return false;
            }
            return true;
        }

        bool read_node_fields(const json& object, const node_kind& kind, graph_node& node, std::string& error)
        {
            const std::string where = "node '" + node.id + "'";
            switch (kind.type)
            {
            case node_type::constant:
            {
                if (!check_keys(object, {"id", "type", "editor", "value"}, where, error))
                {
                    return false;
                }
                const auto value = object.find("value");
                if (value == object.end() || !read_literal(*value, node.value, node.components))
                {
                    error = where + " has no value (a number, or an array of 2 to 4 numbers)";
                    return false;
                }
                return true;
            }
            case node_type::parameter:
            {
                if (!check_keys(object, {"id", "type", "editor", "name", "value_type", "default"}, where, error))
                {
                    return false;
                }
                if (!read_string(object, "name", node.name) || !valid_identifier(node.name))
                {
                    error = where + " has no valid parameter name";
                    return false;
                }
                if (!material_graph_valid_name(node.name))
                {
                    error =
                        where + " names the parameter '" + node.name + "', a name HLSL or the generated shader keeps";
                    return false;
                }
                std::string value_type;
                if (!read_string(object, "value_type", value_type))
                {
                    error = where + " has no value_type";
                    return false;
                }
                node.components = value_type == "float"    ? 1u
                                  : value_type == "float2" ? 2u
                                  : value_type == "float3" ? 3u
                                  : value_type == "float4" ? 4u
                                                           : 0u;
                if (node.components == 0)
                {
                    error = where + " has the value_type '" + value_type + "', not float, float2, float3 or float4";
                    return false;
                }
                if (const auto found = object.find("default"); found != object.end())
                {
                    unsigned int components = 0;
                    if (!read_literal(*found, node.value, components) || components != node.components)
                    {
                        error = where + " has a default that is not a " + value_type;
                        return false;
                    }
                }
                return true;
            }
            case node_type::texture:
            {
                if (!check_keys(
                        object, {"id", "type", "editor", "inputs", "slot", "dimension", "keyword"}, where, error))
                {
                    return false;
                }
                if (!read_string(object, "slot", node.name) || !valid_identifier(node.name))
                {
                    error = where + " has no valid slot name";
                    return false;
                }
                if (!material_graph_valid_name(node.name))
                {
                    error = where + " names the texture slot '" + node.name +
                            "', a name HLSL or the generated shader keeps";
                    return false;
                }
                std::string dimension = "2d";
                if (object.contains("dimension") && !read_string(object, "dimension", dimension))
                {
                    error = where + " has a dimension that is not a string";
                    return false;
                }
                if (dimension != "2d" && dimension != "cube")
                {
                    error = where + " has the dimension '" + dimension + "', not 2d or cube";
                    return false;
                }
                node.cube = dimension == "cube";
                if (object.contains("keyword") && !read_keyword(object, where, node, error))
                {
                    return false;
                }
                return true;
            }
            case node_type::keyword_switch:
            {
                if (!check_keys(object, {"id", "type", "editor", "inputs", "keyword"}, where, error))
                {
                    return false;
                }
                return read_keyword(object, where, node, error);
            }
            default:
                if (kind.shape == node_shape::source)
                {
                    return check_keys(object, {"id", "type", "editor"}, where, error);
                }
                return check_keys(object, {"id", "type", "editor", "inputs"}, where, error);
            }
        }

        // Whether a node of @p type may stand in a graph of the domain: a
        // light function has no surface (no position, normal, view or
        // instance) and only it has the light's direction; only an eye has
        // the point on its iris.
        bool in_domain(node_type type, bool light_function, bool eye)
        {
            switch (type)
            {
            case node_type::iris_uv:
                return eye;
            case node_type::world_position:
            case node_type::world_normal:
            case node_type::view_direction:
            case node_type::camera_position:
            case node_type::instance_tint:
            case node_type::normal_map:
                return !light_function;
            case node_type::light_direction:
                return light_function;
            default:
                return true;
            }
        }

        std::optional<parsed_graph> parse(std::string_view text, std::string& error)
        {
            const json document = json::parse(text, nullptr, false);
            if (document.is_discarded() || !document.is_object())
            {
                error = "it is not a JSON object";
                return std::nullopt;
            }
            if (!check_keys(
                    document,
                    {"format", "version", "name", "domain", "shading_model", "alpha_test", "nodes", "output", "editor"},
                    "the graph",
                    error))
            {
                return std::nullopt;
            }
            std::string format;
            if (!read_string(document, "format", format) || format != material_graph_format)
            {
                error = "its format is not '" + std::string{material_graph_format} + "'";
                return std::nullopt;
            }
            const auto version = document.find("version");
            if (version == document.end() || !version->is_number_unsigned() ||
                version->get<unsigned int>() != material_graph_version)
            {
                error = "its version is not " + std::to_string(material_graph_version);
                return std::nullopt;
            }
            parsed_graph graph;
            if (!read_string(document, "name", graph.name) || !valid_identifier(graph.name))
            {
                error = "it has no valid name (an identifier, the template's name)";
                return std::nullopt;
            }
            if (const auto alpha_test = document.find("alpha_test"); alpha_test != document.end())
            {
                if (!alpha_test->is_boolean())
                {
                    error = "its alpha_test is not true or false";
                    return std::nullopt;
                }
                graph.alpha_test = alpha_test->get<bool>();
            }
            if (const auto domain = document.find("domain"); domain != document.end())
            {
                const std::string name = domain->is_string() ? domain->get<std::string>() : std::string{};
                if (name != material_graph_domain_surface && name != material_graph_domain_light_function)
                {
                    error = "its domain is not '" + std::string{material_graph_domain_surface} + "' or '" +
                            std::string{material_graph_domain_light_function} + "'";
                    return std::nullopt;
                }
                graph.light_function = name == material_graph_domain_light_function;
            }
            if (graph.light_function && graph.alpha_test)
            {
                error = "a light function is not alpha-tested";
                return std::nullopt;
            }
            if (const auto model = document.find("shading_model"); model != document.end())
            {
                const std::string name = model->is_string() ? model->get<std::string>() : std::string{};
                if (name != material_graph_shading_model_standard && name != material_graph_shading_model_eye)
                {
                    error = "its shading_model is not '" + std::string{material_graph_shading_model_standard} +
                            "' or '" + std::string{material_graph_shading_model_eye} + "'";
                    return std::nullopt;
                }
                graph.eye = name == material_graph_shading_model_eye;
            }
            if (graph.eye && (graph.light_function || graph.alpha_test))
            {
                error = "an eye is a surface that is not alpha-tested";
                return std::nullopt;
            }

            const json empty_array = json::array();
            const json& nodes = document.contains("nodes") ? document["nodes"] : empty_array;
            if (!nodes.is_array())
            {
                error = "its nodes are not an array";
                return std::nullopt;
            }
            if (nodes.size() > max_nodes)
            {
                error = "it has " + std::to_string(nodes.size()) + " nodes, more than the " +
                        std::to_string(max_nodes) + " a graph may have";
                return std::nullopt;
            }

            // The ids first, so an input may name a node further down.
            std::map<std::string, std::size_t, std::less<>> ids;
            graph.nodes.resize(nodes.size());
            for (std::size_t i = 0; i < nodes.size(); ++i)
            {
                const json& object = nodes[i];
                graph_node& node = graph.nodes[i];
                if (!object.is_object() || !read_string(object, "id", node.id) || !valid_identifier(node.id))
                {
                    error = "node " + std::to_string(i) + " has no valid id (an identifier)";
                    return std::nullopt;
                }
                if (!ids.emplace(node.id, i).second)
                {
                    error = "the id '" + node.id + "' names two nodes";
                    return std::nullopt;
                }
            }
            for (std::size_t i = 0; i < nodes.size(); ++i)
            {
                const json& object = nodes[i];
                graph_node& node = graph.nodes[i];
                const std::string where = "node '" + node.id + "'";
                std::string type;
                if (!read_string(object, "type", type))
                {
                    error = where + " has no type";
                    return std::nullopt;
                }
                node.kind = find_kind(type);
                if (node.kind == nullptr)
                {
                    error = naming(where, " has the unknown type", type);
                    return std::nullopt;
                }
                if (!read_node_fields(object, *node.kind, node, error))
                {
                    return std::nullopt;
                }
                if (!in_domain(node.kind->type, graph.light_function, graph.eye))
                {
                    const char* reason = node.kind->type == node_type::iris_uv ? ", which only an eye has"
                                         : graph.light_function                ? ", which a light function has not"
                                                                               : ", which only a light function has";
                    error = naming(where, " has the type", type) + reason;
                    return std::nullopt;
                }

                const shape_inputs shape = inputs_of(node.kind->shape);
                const json empty_object = json::object();
                const json& inputs = object.contains("inputs") ? object["inputs"] : empty_object;
                if (!inputs.is_object())
                {
                    error = where + " has inputs that are not an object";
                    return std::nullopt;
                }
                for (const auto& [key, value] : inputs.items())
                {
                    const auto named = std::find(shape.names.begin(), shape.names.begin() + shape.count, key);
                    if (named == shape.names.begin() + shape.count)
                    {
                        error = naming(where, " has the unknown input", key);
                        return std::nullopt;
                    }
                    const auto index = static_cast<std::size_t>(named - shape.names.begin());
                    if (!read_ref(value, ids, naming(where, "'s input", key), node.inputs[index], error))
                    {
                        return std::nullopt;
                    }
                }
                for (std::size_t input = 0; input < shape.required; ++input)
                {
                    if (!node.inputs[input].connected && node.inputs[input].literal_components == 0)
                    {
                        error = where + " has no input '" + std::string{shape.names[input]} + "'";
                        return std::nullopt;
                    }
                }
            }

            const json empty_object = json::object();
            const json& output = document.contains("output") ? document["output"] : empty_object;
            if (!output.is_object())
            {
                error = "its output is not an object";
                return std::nullopt;
            }
            for (const auto& [key, value] : output.items())
            {
                const auto* slot = std::find_if(std::begin(output_slots),
                                                std::end(output_slots),
                                                [&key](const output_slot& candidate) { return candidate.name == key; });
                if (slot == std::end(output_slots))
                {
                    error = "the output '" + key + "' is not one a graph has";
                    return std::nullopt;
                }
                const auto index = static_cast<std::size_t>(slot - std::begin(output_slots));
                if ((index == light_output) != graph.light_function)
                {
                    error = "the output '" + key + "' is not one " +
                            (graph.light_function ? "a light function" : "a surface") + " has";
                    return std::nullopt;
                }
                if (!graph.light_function && !output_in_model(key, graph.eye))
                {
                    error =
                        "the output '" + key + "' is not one " + (graph.eye ? "an eye" : "a standard surface") + " has";
                    return std::nullopt;
                }
                if (!read_ref(value, ids, "the output '" + key + "'", graph.outputs[index], error))
                {
                    return std::nullopt;
                }
            }
            return graph;
        }

        // Works out the width of every node's value, finding cycles and
        // inputs of widths that do not agree.
        class typer
        {
        public:
            explicit typer(const parsed_graph& graph)
                : m_graph(graph), m_state(graph.nodes.size(), visit::unseen), m_width(graph.nodes.size(), 0)
            {
            }

            bool run(std::string& error)
            {
                for (std::size_t i = 0; i < m_graph.nodes.size(); ++i)
                {
                    if (!width_of_node(i, error))
                    {
                        return false;
                    }
                }
                return true;
            }

            unsigned int width(std::size_t node) const
            {
                return m_width[node];
            }

            // The width of a reference, after its swizzle.
            unsigned int width(const value_ref& ref) const
            {
                if (!ref.connected)
                {
                    return ref.literal_components;
                }
                return ref.swizzle.empty() ? m_width[ref.node] : static_cast<unsigned int>(ref.swizzle.size());
            }

            // Checks a reference's swizzle against its node's width.
            bool check_ref(const value_ref& ref, const std::string& where, std::string& error) const
            {
                if (!ref.connected || ref.swizzle.empty())
                {
                    return true;
                }
                const unsigned int available = m_width[ref.node];
                for (const char c : ref.swizzle)
                {
                    if (swizzle_component(c) > available)
                    {
                        error = where + " swizzles '" + ref.swizzle + "' out of the " + type_name(available) +
                                " of node '" + m_graph.nodes[ref.node].id + "'";
                        return false;
                    }
                }
                return true;
            }

        private:
            enum class visit : uint8_t
            {
                unseen,
                active,
                done,
            };

            bool width_of_node(std::size_t index, std::string& error)
            {
                if (m_state[index] == visit::done)
                {
                    return true;
                }
                const graph_node& node = m_graph.nodes[index];
                if (m_state[index] == visit::active)
                {
                    error = "node '" + node.id + "' is part of a cycle";
                    return false;
                }
                m_state[index] = visit::active;
                const shape_inputs shape = inputs_of(node.kind->shape);
                std::array<unsigned int, 4> widths{};
                for (std::size_t i = 0; i < shape.count; ++i)
                {
                    const value_ref& ref = node.inputs[i];
                    if (ref.connected && !width_of_node(ref.node, error))
                    {
                        return false;
                    }
                    const std::string where = "node '" + node.id + "'s input '" + std::string{shape.names[i]} + "'";
                    if (!check_ref(ref, where, error))
                    {
                        return false;
                    }
                    widths[i] = width(ref);
                }
                const std::optional<unsigned int> result = result_width(node, widths, error);
                if (!result)
                {
                    return false;
                }
                m_width[index] = *result;
                m_state[index] = visit::done;
                return true;
            }

            // The width of a and b together: one, or the other's where one is a scalar.
            static std::optional<unsigned int> merge(unsigned int a, unsigned int b)
            {
                if (a == b || b == 1)
                {
                    return a;
                }
                if (a == 1)
                {
                    return b;
                }
                return std::nullopt;
            }

            std::optional<unsigned int>
            result_width(const graph_node& node, const std::array<unsigned int, 4>& widths, std::string& error) const
            {
                const std::string where = "node '" + node.id + "'";
                const shape_inputs shape = inputs_of(node.kind->shape);
                const auto mismatch = [&](std::size_t a, std::size_t b)
                {
                    error = where + "'s inputs '" + std::string{shape.names[a]} + "' (" + type_name(widths[a]) +
                            ") and '" + std::string{shape.names[b]} + "' (" + type_name(widths[b]) +
                            ") are of widths that do not agree";
                    return std::nullopt;
                };
                switch (node.kind->shape)
                {
                case node_shape::source:
                    return source_width(node);
                case node_shape::texture:
                    if (node.cube)
                    {
                        if (widths[1] != 3 || node.inputs[0].connected || node.inputs[0].literal_components != 0)
                        {
                            error = where + " samples a cube, which takes a float3 input 'direction' and no 'uv'";
                            return std::nullopt;
                        }
                    }
                    else if ((widths[0] != 0 && widths[0] != 2) || widths[1] != 0)
                    {
                        error = where + " samples a 2D texture, which takes a float2 input 'uv' and no 'direction'";
                        return std::nullopt;
                    }
                    return 4u;
                case node_shape::binary:
                case node_shape::select:
                {
                    const std::optional<unsigned int> merged = merge(widths[0], widths[1]);
                    return merged ? merged : mismatch(0, 1);
                }
                case node_shape::dot:
                    if (widths[0] != widths[1])
                    {
                        return mismatch(0, 1);
                    }
                    return 1u;
                case node_shape::cross:
                    if (widths[0] != 3 || widths[1] != 3)
                    {
                        error = where + " takes two float3 inputs";
                        return std::nullopt;
                    }
                    return 3u;
                case node_shape::lerp:
                case node_shape::clamp:
                {
                    const std::optional<unsigned int> first = merge(widths[0], widths[1]);
                    if (!first)
                    {
                        return mismatch(0, 1);
                    }
                    const std::optional<unsigned int> all = merge(*first, widths[2]);
                    return all ? all : mismatch(0, 2);
                }
                case node_shape::unary:
                    return widths[0];
                case node_shape::vector:
                    if (widths[0] < 2)
                    {
                        error = where + " takes a vector";
                        return std::nullopt;
                    }
                    return widths[0];
                case node_shape::length:
                    return 1u;
                case node_shape::combine:
                {
                    unsigned int count = 0;
                    for (std::size_t i = 0; i < 4; ++i)
                    {
                        if (widths[i] == 0)
                        {
                            break;
                        }
                        if (widths[i] != 1)
                        {
                            error = where + "'s input '" + std::string{shape.names[i]} + "' is not a float";
                            return std::nullopt;
                        }
                        ++count;
                    }
                    for (std::size_t i = count; i < 4; ++i)
                    {
                        if (widths[i] != 0)
                        {
                            error = where + " has the input '" + std::string{shape.names[i]} + "' without '" +
                                    std::string{shape.names[i - 1]} + "'";
                            return std::nullopt;
                        }
                    }
                    return count;
                }
                case node_shape::normal_map:
                    if (widths[0] != 3)
                    {
                        error = where + " takes a float3 input 'normal'";
                        return std::nullopt;
                    }
                    return 3u;
                }
                return std::nullopt;
            }

            static unsigned int source_width(const graph_node& node)
            {
                switch (node.kind->type)
                {
                case node_type::uv:
                case node_type::iris_uv:
                    return 2;
                case node_type::time:
                    return 1;
                case node_type::instance_tint:
                    return 4;
                case node_type::constant:
                case node_type::parameter:
                    return node.components;
                default:
                    return 3;
                }
            }

            const parsed_graph& m_graph;
            std::vector<visit> m_state;
            std::vector<unsigned int> m_width;
        };

        // The declarations a graph makes on its template: the environment's,
        // then its own parameters, texture slots and keywords, checked for
        // clashes between the nodes that name them.
        bool declare(const parsed_graph& graph, material_graph_shader& shader, std::string& error)
        {
            // A light function lights no surface, so it has no environment.
            if (!graph.light_function)
            {
                material_graph_parameter environment{};
                environment.name = material_graph_environment::parameter;
                environment.components = 4;
                environment.default_value = {0.0f, 1.0f, 0.0f, 0.0f};
                shader.parameters.push_back(environment);
                shader.textures.push_back({std::string{material_graph_environment::irradiance}, true, {}});
                shader.textures.push_back({std::string{material_graph_environment::prefiltered}, true, {}});
                shader.textures.push_back({std::string{material_graph_environment::brdf_table}, false, {}});
            }
            // An eye declares the eye's parameters after the environment's,
            // which its instances write from their look.
            if (graph.eye)
            {
                for (const std::string_view name : material_graph_eye::parameters)
                {
                    material_graph_parameter parameter{};
                    parameter.name = name;
                    parameter.components = 4;
                    shader.parameters.push_back(parameter);
                }
            }

            const auto add_keyword = [&shader](const std::string& keyword)
            {
                if (!keyword.empty() &&
                    std::find(shader.keywords.begin(), shader.keywords.end(), keyword) == shader.keywords.end())
                {
                    shader.keywords.push_back(keyword);
                }
            };
            std::size_t own_textures = 0;
            for (const graph_node& node : graph.nodes)
            {
                const std::string where = "node '" + node.id + "'";
                if (node.kind->type == node_type::parameter)
                {
                    if (is_environment_name(node.name))
                    {
                        error = where + " names the parameter '" + node.name + "', which the environment's uses";
                        return false;
                    }
                    if (graph.eye && std::find(material_graph_eye::parameters.begin(),
                                               material_graph_eye::parameters.end(),
                                               node.name) != material_graph_eye::parameters.end())
                    {
                        error = where + " names the parameter '" + node.name + "', which the eye's uses";
                        return false;
                    }
                    const auto found =
                        std::find_if(shader.parameters.begin(),
                                     shader.parameters.end(),
                                     [&node](const material_graph_parameter& p) { return p.name == node.name; });
                    if (found == shader.parameters.end())
                    {
                        shader.parameters.push_back({node.name, node.components, node.value});
                    }
                    else if (found->components != node.components || found->default_value != node.value)
                    {
                        error = where + " declares the parameter '" + node.name +
                                "' unlike another node: its value_type or default differs";
                        return false;
                    }
                }
                else if (node.kind->type == node_type::texture)
                {
                    if (is_environment_name(node.name))
                    {
                        error = where + " names the texture slot '" + node.name + "', which the environment's uses";
                        return false;
                    }
                    const auto found =
                        std::find_if(shader.textures.begin(),
                                     shader.textures.end(),
                                     [&node](const material_graph_texture& t) { return t.name == node.name; });
                    if (found == shader.textures.end())
                    {
                        if (++own_textures > material_graph_max_textures)
                        {
                            error = where + " declares a texture slot beyond the " +
                                    std::to_string(material_graph_max_textures) + " a graph may have";
                            return false;
                        }
                        shader.textures.push_back({node.name, node.cube, node.keyword});
                    }
                    else if (found->cube != node.cube || found->keyword != node.keyword)
                    {
                        error = where + " declares the texture slot '" + node.name +
                                "' unlike another node: its dimension or keyword differs";
                        return false;
                    }
                    add_keyword(node.keyword);
                }
                else if (node.kind->type == node_type::keyword_switch)
                {
                    add_keyword(node.keyword);
                }
            }
            // A parameter and a slot share the record's namespace.
            for (const material_graph_texture& texture : shader.textures)
            {
                for (const material_graph_parameter& parameter : shader.parameters)
                {
                    if (texture.name == parameter.name)
                    {
                        error = "the name '" + texture.name + "' is both a parameter and a texture slot";
                        return false;
                    }
                }
            }
            // A keyword is a macro in the variants that set it, which would
            // replace a declaration of its name.
            std::size_t own_keywords = 0;
            for (const std::string& keyword : shader.keywords)
            {
                const bool parameter =
                    std::any_of(shader.parameters.begin(),
                                shader.parameters.end(),
                                [&keyword](const material_graph_parameter& p) { return p.name == keyword; });
                const bool slot =
                    std::any_of(shader.textures.begin(),
                                shader.textures.end(),
                                [&keyword](const material_graph_texture& t) { return t.name == keyword; });
                if (parameter || slot)
                {
                    error = "the keyword '" + keyword + "' is also a " + (parameter ? "parameter" : "texture slot") +
                            "'s name";
                    return false;
                }
                if (!is_engine_keyword(keyword) && ++own_keywords > material_graph_max_keywords)
                {
                    error = "the graph switches on more keywords of its own than the " +
                            std::to_string(material_graph_max_keywords) + " a graph may have";
                    return false;
                }
            }
            return true;
        }

        // Writes the HLSL that evaluates the graph into graph_surface. Each
        // node the outputs reach is written once, in the scope every read of
        // it shares: the top level, or a keyword branch (the #ifdef or #else
        // of a keyword_switch, nested as the switches are) when only that
        // branch reads it, so a texture read only where its keyword is set
        // is sampled only there. A node that both branches of a switch read,
        // or two switches' branches, is written in the scope around them, so
        // the text grows with the graph and not with the paths through it.
        class emitter
        {
        public:
            emitter(const parsed_graph& graph, const typer& types) : m_graph(graph), m_types(types) {}

            // The statements that fill graph_surface, or nothing when they
            // would be longer than max_body_size.
            std::optional<std::string> run()
            {
                std::vector<bool> visited(m_graph.nodes.size(), false);
                for (const value_ref& output : m_graph.outputs)
                {
                    if (output.connected)
                    {
                        order(output.node, visited);
                    }
                }
                place();
                write_scope(top_level);
                if (m_too_long)
                {
                    return std::nullopt;
                }
                for (std::size_t i = 0; i < std::size(output_slots); ++i)
                {
                    const value_ref& output = m_graph.outputs[i];
                    if (!output.connected && output.literal_components == 0)
                    {
                        continue;
                    }
                    m_body += "    surface." + std::string{output_slots[i].member} + " = " +
                              fit(output, output_slots[i].components) + ";\n";
                }
                return m_body;
            }

            // Checks every output's width; outputs take a scalar or a vector at least as wide.
            static bool check_outputs(const parsed_graph& graph, const typer& types, std::string& error)
            {
                for (std::size_t i = 0; i < std::size(output_slots); ++i)
                {
                    const value_ref& output = graph.outputs[i];
                    const std::string where = "the output '" + std::string{output_slots[i].name} + "'";
                    if (!types.check_ref(output, where, error))
                    {
                        return false;
                    }
                    const unsigned int width = types.width(output);
                    if (width != 0 && width != 1 && width < output_slots[i].components)
                    {
                        error =
                            where + " takes a " + type_name(output_slots[i].components) + ", not a " + type_name(width);
                        return false;
                    }
                }
                return true;
            }

        private:
            // A scope statements are written in: the top level, or one
            // branch of a keyword_switch, inside the scope the switch is
            // written in.
            struct scope
            {
                std::size_t parent{0};
                std::size_t depth{0};
                // The nodes written here, in the order they are written.
                std::vector<std::size_t> members;
            };

            static constexpr std::size_t top_level = 0;

            // Appends the nodes @p index reads, then @p index: every node
            // after what it reads.
            void order(std::size_t index, std::vector<bool>& visited)
            {
                if (visited[index])
                {
                    return;
                }
                visited[index] = true;
                for (const value_ref& input : m_graph.nodes[index].inputs)
                {
                    if (input.connected)
                    {
                        order(input.node, visited);
                    }
                }
                m_order.push_back(index);
            }

            // The scope of the branch of the keyword_switch @p select that
            // reads its input @p input, made the first time it is asked for.
            std::size_t branch(std::size_t select, std::size_t input)
            {
                const auto key = std::make_pair(select, input);
                if (const auto found = m_branches.find(key); found != m_branches.end())
                {
                    return found->second;
                }
                const std::size_t parent = m_place[select];
                m_scopes.push_back({parent, m_scopes[parent].depth + 1, {}});
                m_branches.emplace(key, m_scopes.size() - 1);
                return m_scopes.size() - 1;
            }

            // The innermost scope both @p a and @p b are inside.
            std::size_t common_scope(std::size_t a, std::size_t b) const
            {
                while (m_scopes[a].depth > m_scopes[b].depth)
                {
                    a = m_scopes[a].parent;
                }
                while (m_scopes[b].depth > m_scopes[a].depth)
                {
                    b = m_scopes[b].parent;
                }
                while (a != b)
                {
                    a = m_scopes[a].parent;
                    b = m_scopes[b].parent;
                }
                return a;
            }

            // Gives every node the outputs reach the innermost scope all of
            // its reads share: an output reads at the top level, a node in
            // its own scope, a keyword_switch in the branch of the input.
            // A node is placed after every node that reads it.
            void place()
            {
                std::vector<std::vector<std::pair<std::size_t, std::size_t>>> readers(m_graph.nodes.size());
                for (const std::size_t index : m_order)
                {
                    const graph_node& node = m_graph.nodes[index];
                    for (std::size_t input = 0; input < node.inputs.size(); ++input)
                    {
                        if (node.inputs[input].connected)
                        {
                            readers[node.inputs[input].node].emplace_back(index, input);
                        }
                    }
                }
                std::vector<bool> output_reads(m_graph.nodes.size(), false);
                for (const value_ref& output : m_graph.outputs)
                {
                    if (output.connected)
                    {
                        output_reads[output.node] = true;
                    }
                }
                m_scopes.push_back({});
                m_place.assign(m_graph.nodes.size(), top_level);
                for (auto node = m_order.rbegin(); node != m_order.rend(); ++node)
                {
                    const std::size_t index = *node;
                    std::optional<std::size_t> shared;
                    const auto meet = [&](std::size_t read)
                    { shared = shared.has_value() ? common_scope(*shared, read) : read; };
                    if (output_reads[index])
                    {
                        meet(top_level);
                    }
                    for (const auto& [reader, input] : readers[index])
                    {
                        meet(m_graph.nodes[reader].kind->shape == node_shape::select ? branch(reader, input)
                                                                                     : m_place[reader]);
                    }
                    m_place[index] = shared.value_or(top_level);
                }
                for (const std::size_t index : m_order)
                {
                    m_scopes[m_place[index]].members.push_back(index);
                }
            }

            // Writes the nodes placed in @p where, stopping once the body is
            // longer than max_body_size.
            void write_scope(std::size_t where)
            {
                for (std::size_t i = 0; i < m_scopes[where].members.size(); ++i)
                {
                    if (m_body.size() > max_body_size)
                    {
                        m_too_long = true;
                        return;
                    }
                    write_node(m_scopes[where].members[i]);
                }
            }

            static std::string variable(std::size_t index)
            {
                return "node" + std::to_string(index);
            }

            // Writes the statement that computes a node; a keyword_switch's
            // is an #ifdef whose branches write what only they read and then
            // set its variable.
            void write_node(std::size_t index)
            {
                const graph_node& node = m_graph.nodes[index];
                const unsigned int width = m_types.width(index);
                const std::string type = type_name(width);
                if (node.kind->shape == node_shape::select)
                {
                    m_body += "    " + type + " " + variable(index) + "; // " + node.id + "\n";
                    m_body += "#ifdef " + node.keyword + "\n";
                    write_branch(index, 0, width);
                    m_body += "#else\n";
                    write_branch(index, 1, width);
                    m_body += "#endif\n";
                    return;
                }
                m_body += "    " + type + " " + variable(index) + " = " + expression_of(node, width) + "; // " +
                          node.id + "\n";
            }

            void write_branch(std::size_t select, std::size_t input, unsigned int width)
            {
                if (const auto found = m_branches.find(std::make_pair(select, input)); found != m_branches.end())
                {
                    write_scope(found->second);
                }
                m_body += "    " + variable(select) + " = " + fit(m_graph.nodes[select].inputs[input], width) + ";\n";
            }

            std::string reference(const value_ref& ref)
            {
                if (!ref.connected)
                {
                    return vector_literal(ref.literal, ref.literal_components);
                }
                const std::string name = variable(ref.node);
                return ref.swizzle.empty() ? name : name + "." + ref.swizzle;
            }

            // A reference widened from a scalar to @p components, or
            // narrowed to its leading ones.
            std::string fit(const value_ref& ref, unsigned int components)
            {
                const unsigned int width = m_types.width(ref);
                std::string text = reference(ref);
                if (width == components)
                {
                    return text;
                }
                if (width == 1)
                {
                    return "((" + type_name(components) + ")(" + text + "))";
                }
                return "(" + text + ")." + std::string{"xyzw"}.substr(0, components);
            }

            std::string expression_of(const graph_node& node, unsigned int components)
            {
                const shape_inputs shape = inputs_of(node.kind->shape);
                std::array<std::string, 4> in;
                for (std::size_t i = 0; i < shape.count; ++i)
                {
                    const value_ref& ref = node.inputs[i];
                    if (ref.connected || ref.literal_components != 0)
                    {
                        in[i] = reference(ref);
                    }
                }
                // An intrinsic's scalar argument, widened to the result's width.
                const auto widened = [&](std::size_t i)
                {
                    const unsigned int width = m_types.width(node.inputs[i]);
                    if (width == components || width != 1)
                    {
                        return in[i];
                    }
                    return "((" + type_name(components) + ")(" + in[i] + "))";
                };
                const std::string hlsl{node.kind->hlsl};
                switch (node.kind->shape)
                {
                case node_shape::source:
                    return source_expression(node);
                case node_shape::texture:
                    if (node.cube)
                    {
                        return "material_texture_cube(" + node.name + ").Sample(material_sampler(" + node.name + "), " +
                               in[1] + ")";
                    }
                    return "material_texture_2d(" + node.name + ").Sample(material_sampler(" + node.name + "), " +
                           (in[0].empty() ? std::string{"input.texCoord"} : in[0]) + ")";
                case node_shape::binary:
                    if (hlsl.size() == 1)
                    {
                        // An operator widens a scalar itself, as the
                        // standard material's arithmetic does.
                        return "(" + in[0] + " " + hlsl + " " + in[1] + ")";
                    }
                    return hlsl + "(" + widened(0) + ", " + widened(1) + ")";
                case node_shape::dot:
                case node_shape::cross:
                    return hlsl + "(" + in[0] + ", " + in[1] + ")";
                case node_shape::lerp:
                case node_shape::clamp:
                    return hlsl + "(" + widened(0) + ", " + widened(1) + ", " + widened(2) + ")";
                case node_shape::unary:
                    if (node.kind->type == node_type::one_minus)
                    {
                        return "(1.0 - " + in[0] + ")";
                    }
                    if (node.kind->type == node_type::negate)
                    {
                        return "(-" + in[0] + ")";
                    }
                    return hlsl + "(" + in[0] + ")";
                case node_shape::vector:
                case node_shape::length:
                    return hlsl + "(" + in[0] + ")";
                case node_shape::combine:
                {
                    std::string text = type_name(components) + "(";
                    for (unsigned int i = 0; i < components; ++i)
                    {
                        text += (i == 0 ? "" : ", ") + in[i];
                    }
                    return text + ")";
                }
                case node_shape::select:
                    return {};
                case node_shape::normal_map:
                    return "graph_normal_map(input, " + in[0] + ")";
                }
                return {};
            }

            static std::string source_expression(const graph_node& node)
            {
                switch (node.kind->type)
                {
                case node_type::uv:
                    return "input.texCoord";
                case node_type::world_position:
                    return "input.worldPosition";
                case node_type::world_normal:
                    return "normalize(input.worldNormal)";
                case node_type::view_direction:
                    return "normalize(input.cameraPosition - input.worldPosition)";
                case node_type::camera_position:
                    return "input.cameraPosition";
                case node_type::time:
                    return "graph_time()";
                case node_type::instance_tint:
                    return "graph_instance_tint(input)";
                case node_type::light_direction:
                    return "input.direction";
                case node_type::iris_uv:
                    return "eye_graph_iris_uv()";
                case node_type::constant:
                    return vector_literal(node.value, node.components);
                case node_type::parameter:
                    return "material_param(" + node.name + ")";
                default:
                    return {};
                }
            }

            const parsed_graph& m_graph;
            const typer& m_types;
            // The nodes the outputs reach, each after what it reads.
            std::vector<std::size_t> m_order;
            // The scope each node is written in.
            std::vector<std::size_t> m_place;
            std::vector<scope> m_scopes;
            // The scope of each keyword_switch's branch, by the switch and its input.
            std::map<std::pair<std::size_t, std::size_t>, std::size_t> m_branches;
            std::string m_body;
            bool m_too_long{false};
        };
    } // namespace

    std::optional<material_graph_shader>
    generate_material_graph(std::string_view text, std::string_view label, std::string& error)
    {
        std::optional<parsed_graph> graph = parse(text, error);
        if (!graph)
        {
            return std::nullopt;
        }
        typer types{*graph};
        if (!types.run(error) || !emitter::check_outputs(*graph, types, error))
        {
            return std::nullopt;
        }
        material_graph_shader shader;
        shader.name = graph->name;
        shader.alpha_test = graph->alpha_test;
        shader.light_function = graph->light_function;
        shader.eye = graph->eye;
        if (!declare(*graph, shader, error))
        {
            return std::nullopt;
        }

        emitter emit{*graph, types};
        const std::optional<std::string> body = emit.run();
        if (!body)
        {
            error = "the graph generates a shader longer than " + std::to_string(max_body_size / 1024) + " KiB";
            return std::nullopt;
        }
        if (graph->light_function)
        {
            shader.source = "// The light function graph " + std::string{label} +
                            ", generated by the engine (assets/material_graph.hpp).\n"
                            "#include \"include/light_function.hlsli\"\n"
                            "\n"
                            "void evaluate_light_function(light_function_input input, inout light_function_output "
                            "surface)\n"
                            "{\n" +
                            *body +
                            "}\n"
                            "\n"
                            "#include \"include/light_function_stages.hlsli\"\n";
            return shader;
        }
        if (graph->eye)
        {
            shader.source = "// The eye material graph " + std::string{label} +
                            ", generated by the engine (assets/material_graph.hpp).\n"
                            "#include \"include/eye_graph.hlsli\"\n"
                            "\n"
                            "void evaluate_eye_surface(vertex_output input, inout eye_graph_surface surface)\n"
                            "{\n" +
                            *body +
                            "}\n"
                            "\n"
                            "#include \"include/eye_graph_stages.hlsli\"\n";
            return shader;
        }
        shader.source = "// The material graph " + std::string{label} +
                        ", generated by the engine (assets/material_graph.hpp).\n"
                        "#include \"include/material_graph.hlsli\"\n"
                        "\n"
                        "void evaluate_graph_surface(vertex_output input, inout graph_surface surface)\n"
                        "{\n" +
                        *body +
                        "}\n"
                        "\n"
                        "#include \"include/material_graph_stages.hlsli\"\n";
        return shader;
    }

    bool material_graph_valid_name(std::string_view name)
    {
        return valid_identifier(name) && !listed(hlsl_reserved, name) && !is_hlsl_type(name) &&
               !listed(generated_shader_macros, name) && !is_engine_keyword(name) && !name.starts_with("BINDING_");
    }

    bool material_graph_valid_keyword(std::string_view name)
    {
        if (is_engine_keyword(name))
        {
            return true;
        }
        return is_upper_snake(name) && material_graph_valid_name(name) && !listed(generated_shader_upper_names, name);
    }

    std::string material_graph_shader_source(std::string_view path, std::string_view text)
    {
        std::string error;
        std::optional<material_graph_shader> shader = generate_material_graph(text, path, error);
        if (!shader)
        {
            throw std::runtime_error{"material graph '" + std::string{path} + "': " + error};
        }
        return std::move(shader->source);
    }

    std::string material_graph_shader_path(std::string_view graph_path)
    {
        if (!graph_path.ends_with(material_graph_extension) || graph_path.size() == material_graph_extension.size())
        {
            return {};
        }
        std::string path{graph_path.substr(0, graph_path.size() - material_graph_extension.size())};
        path += material_graph_shader_extension;
        return path;
    }
} // namespace assets
