// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::material_parameter;
    using rendering_engine::material_parameter_type;
    using rendering_engine::material_texture_slot;

    std::string define_value(const rendering_engine::gpu::shader_defines& defines, const std::string& name)
    {
        for (const auto& [define, value] : defines)
        {
            if (define == name)
            {
                return value;
            }
        }
        return "<absent>";
    }

    rendering_engine::material_template_descriptor valid_descriptor()
    {
        rendering_engine::material_template_descriptor descriptor{};
        descriptor.name = "rim";
        descriptor.vertex_shader.path = "game/rim.vert.glsl";
        descriptor.fragment_shader.path = "game/rim.frag.glsl";
        descriptor.parameters = {{"tint", material_parameter_type::float4, {1.0f, 1.0f, 1.0f, 1.0f}}};
        descriptor.textures = {{"albedo", rendering_engine::gpu::texture_dimension::d2, "USE_ALBEDO_MAP"}};
        descriptor.keywords = {"SCROLL"};
        return descriptor;
    }
} // namespace

TEST_CASE("material parameters: members are laid out in declaration order by the std140 rules")
{
    const rendering_engine::material_parameter_layout layout =
        rendering_engine::layout_material_parameters({{"speed", material_parameter_type::float1, {}},
                                                      {"tint", material_parameter_type::float4, {}},
                                                      {"offset", material_parameter_type::float2, {}},
                                                      {"axis", material_parameter_type::float3, {}},
                                                      {"count", material_parameter_type::int1, {}},
                                                      {"mask", material_parameter_type::uint1, {}}});
    REQUIRE(layout.members.size() == 6);
    CHECK(layout.find("speed")->offset == 0);
    CHECK(layout.find("tint")->offset == 16);
    CHECK(layout.find("offset")->offset == 32);
    CHECK(layout.find("axis")->offset == 48);
    // A scalar packs into the vec3's trailing four bytes, as in GLSL.
    CHECK(layout.find("count")->offset == 60);
    CHECK(layout.find("mask")->offset == 64);
    CHECK(layout.size == 80);
    CHECK(layout.find("missing") == nullptr);
    CHECK(rendering_engine::layout_material_parameters({}).size == 0);
}

TEST_CASE("material parameters: the defaults are written at each member's offset")
{
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"speed", material_parameter_type::float1, {2.5f, 9.0f, 9.0f, 9.0f}},
         {"tint", material_parameter_type::float4, {0.1f, 0.2f, 0.3f, 0.4f}},
         {"count", material_parameter_type::int1, {-3.0f, 0.0f, 0.0f, 0.0f}}});
    const std::vector<std::byte> bytes = rendering_engine::material_parameter_defaults(layout);
    REQUIRE(bytes.size() == layout.size);
    float speed = 0.0f;
    std::memcpy(&speed, bytes.data(), sizeof(speed));
    CHECK(speed == 2.5f);
    float padding = -1.0f;
    std::memcpy(&padding, bytes.data() + 4, sizeof(padding));
    CHECK(padding == 0.0f);
    float tint_w = 0.0f;
    std::memcpy(&tint_w, bytes.data() + 16 + 12, sizeof(tint_w));
    CHECK(tint_w == 0.4f);
    int32_t count = 0;
    std::memcpy(&count, bytes.data() + 32, sizeof(count));
    CHECK(count == -3);
}

TEST_CASE("material parameters: names are GLSL identifiers outside the reserved prefixes")
{
    CHECK(rendering_engine::valid_material_identifier("rim_power"));
    CHECK(rendering_engine::valid_material_identifier("SCROLL_UV2"));
    CHECK_FALSE(rendering_engine::valid_material_identifier(""));
    CHECK_FALSE(rendering_engine::valid_material_identifier("2fast"));
    CHECK_FALSE(rendering_engine::valid_material_identifier("rim power"));
    CHECK_FALSE(rendering_engine::valid_material_identifier("gl_Position"));
    CHECK_FALSE(rendering_engine::valid_material_identifier("ae_material"));
    CHECK_FALSE(rendering_engine::valid_material_identifier("AE_MATERIAL_SET"));
    CHECK_FALSE(rendering_engine::valid_material_identifier("double__underscore"));
}

TEST_CASE("material parameters: invalid declarations are reported with the reason")
{
    using rendering_engine::validate_material_declarations;
    const std::vector<material_parameter> tint = {{"tint", material_parameter_type::float4, {}}};
    CHECK_FALSE(validate_material_declarations(tint, {{"albedo", {}, ""}}, {"SCROLL"}).has_value());

    CHECK(validate_material_declarations({{"tint", {}, {}}, {"tint", {}, {}}}, {}, {}).has_value());
    CHECK(validate_material_declarations(tint, {{"tint", {}, ""}}, {}).has_value());
    CHECK(validate_material_declarations({}, {}, {"USE_NORMAL_MAP"}).has_value());
    CHECK(validate_material_declarations({}, {}, {"SCROLL", "SCROLL"}).has_value());
    CHECK(validate_material_declarations({}, {{"albedo", {}, "NO_SUCH_KEYWORD"}}, {}).has_value());
    CHECK_FALSE(validate_material_declarations({}, {{"albedo", {}, "USE_ALBEDO_MAP"}}, {}).has_value());
    CHECK(validate_material_declarations({}, {{"volume", rendering_engine::gpu::texture_dimension::d3, ""}}, {})
              .has_value());

    std::vector<material_texture_slot> slots;
    for (uint32_t i = 0; i <= rendering_engine::max_material_texture_slots; ++i)
    {
        slots.push_back({"map" + std::to_string(i), {}, ""});
    }
    CHECK(validate_material_declarations({}, slots, {}).has_value());
    slots.pop_back();
    CHECK_FALSE(validate_material_declarations({}, slots, {}).has_value());

    std::vector<std::string> keywords;
    for (uint32_t i = 0; i <= rendering_engine::max_template_keywords; ++i)
    {
        keywords.push_back("K" + std::to_string(i));
    }
    CHECK(validate_material_declarations({}, {}, keywords).has_value());
}

TEST_CASE("material parameters: the template's own keywords take bits the engine keywords leave free")
{
    uint32_t engine_mask = 0;
    for (const rendering_engine::material_keyword keyword : rendering_engine::all_material_keywords)
    {
        engine_mask |= rendering_engine::keyword_bit(keyword);
    }
    for (uint32_t i = 0; i < rendering_engine::max_template_keywords; ++i)
    {
        CHECK((rendering_engine::template_keyword_bit(i) & engine_mask) == 0);
    }
    CHECK(rendering_engine::template_keyword_bit(rendering_engine::max_template_keywords - 1) == 0x80000000u);
}

TEST_CASE("material parameters: texture slots take distinct material bindings below the sampler offset")
{
    std::vector<uint32_t> seen;
    for (uint32_t i = 0; i < rendering_engine::max_material_texture_slots; ++i)
    {
        const uint32_t binding = rendering_engine::material_texture_binding(i);
        CHECK(binding < rendering_engine::gpu::shader_bindings::sampler_offset);
        CHECK(binding != rendering_engine::gpu::shader_bindings::material_params);
        for (const uint32_t other : seen)
        {
            CHECK(binding != other);
        }
        seen.push_back(binding);
    }
}

TEST_CASE("material parameters: the generated defines declare the block and the slots in the material set")
{
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    const rendering_engine::gpu::shader_defines defines =
        rendering_engine::material_declaration_defines(layout,
                                                       {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""}},
                                                       2,
                                                       rendering_engine::gpu::shader_language::glsl);
    CHECK(define_value(defines, "AE_MATERIAL_SET") == "2");
    CHECK(define_value(defines, "AE_MATERIAL_PARAMS") == "vec4 tint; float speed;");
    const std::string textures = define_value(defines, "AE_MATERIAL_TEXTURES");
    CHECK(textures.find("binding = 4) uniform texture2D ae_texture_albedo;") != std::string::npos);
    CHECK(textures.find("binding = 36) uniform sampler ae_sampler_albedo;") != std::string::npos);

    const rendering_engine::gpu::shader_defines none = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters({}), {}, 2, rendering_engine::gpu::shader_language::glsl);
    CHECK(define_value(none, "AE_MATERIAL_PARAMS") == "<absent>");
    CHECK(define_value(none, "AE_MATERIAL_TEXTURES") == "<absent>");
}

TEST_CASE("material parameters: a shader reads the declarations through the per-material macros")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    rendering_engine::gpu::shader_compile_options options{};
    options.name = "material parameters test";
    options.defines =
        rendering_engine::material_declaration_defines(layout,
                                                       {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""},
                                                        {"sky", rendering_engine::gpu::texture_dimension::cube, ""}},
                                                       2,
                                                       rendering_engine::gpu::shader_language::glsl);
    const std::vector<uint32_t> spirv = rendering_engine::gpu::compile_glsl_to_spirv(
        "#version 450\n"
        "#include \"include/per_material.glsl\"\n"
        "layout(location = 0) in vec2 uv;\n"
        "layout(location = 0) out vec4 out_color;\n"
        "void main()\n"
        "{\n"
        "    vec4 albedo = texture(material_texture_2d(albedo), uv * material_param(speed));\n"
        "    vec4 sky = texture(material_texture_cube(sky), vec3(uv, 1.0));\n"
        "    out_color = albedo * sky * material_param(tint);\n"
        "}\n",
        rendering_engine::gpu::shader_stage::fragment,
        options);
    CHECK_FALSE(spirv.empty());
}

TEST_CASE("material parameters: a record read by index holds the block, then two indices per texture slot")
{
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    CHECK(layout.size == 32);
    // The index words are uvec4s holding two slots each, at least one.
    CHECK(rendering_engine::material_record_texture_words(0) == 1);
    CHECK(rendering_engine::material_record_texture_words(2) == 1);
    CHECK(rendering_engine::material_record_texture_words(3) == 2);
    CHECK(rendering_engine::material_record_size(layout, 3) == 32 + 2 * 16);
    CHECK(rendering_engine::material_record_size(rendering_engine::layout_material_parameters({}), 0) == 16);

    const rendering_engine::gpu::shader_defines defines =
        rendering_engine::material_declaration_defines(layout,
                                                       {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""},
                                                        {"sky", rendering_engine::gpu::texture_dimension::cube, ""}},
                                                       2,
                                                       rendering_engine::gpu::shader_language::glsl);
    CHECK(define_value(defines, "AE_MATERIAL_TEXTURE_WORDS") == "1");
    CHECK(define_value(defines, "AE_MATERIAL_TEXTURE_albedo") == "0u");
    CHECK(define_value(defines, "AE_MATERIAL_TEXTURE_sky") == "1u");
}

TEST_CASE("material parameters: the per-material macros compile against a record read by index")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    rendering_engine::gpu::shader_compile_options options{};
    options.name = "material parameters by index test";
    options.defines =
        rendering_engine::material_declaration_defines(layout,
                                                       {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""},
                                                        {"sky", rendering_engine::gpu::texture_dimension::cube, ""}},
                                                       2,
                                                       rendering_engine::gpu::shader_language::glsl);
    options.defines.emplace_back("AE_MATERIAL_BY_INDEX", "");
    const std::vector<uint32_t> fragment = rendering_engine::gpu::compile_glsl_to_spirv(
        "#version 450\n"
        "#include \"include/per_material.glsl\"\n"
        "layout(location = 0) in vec2 uv;\n"
        "layout(location = 0) out vec4 out_color;\n"
        "void main()\n"
        "{\n"
        "    vec4 albedo = texture(material_texture_2d(albedo), uv * material_param(speed));\n"
        "    vec4 sky = texture(material_texture_cube(sky), vec3(uv, 1.0));\n"
        "    out_color = albedo * sky * material_param(tint);\n"
        "}\n",
        rendering_engine::gpu::shader_stage::fragment,
        options);
    CHECK_FALSE(fragment.empty());

    // The vertex stage hands the slot on from include/per_draw.glsl alone,
    // around the shader's own main, and may read the record too.
    options.defines.emplace_back("AE_MATERIAL_VERTEX_STAGE", "");
    const std::vector<uint32_t> vertex = rendering_engine::gpu::compile_glsl_to_spirv(
        "#version 450\n"
        "#include \"include/per_draw.glsl\"\n"
        "#include \"include/per_material.glsl\"\n"
        "layout(location = 0) in vec3 position;\n"
        "void main()\n"
        "{\n"
        "    gl_Position = u_draw.modelMatrix * vec4(position * material_param(speed), 1.0);\n"
        "}\n",
        rendering_engine::gpu::shader_stage::vertex,
        options);
    CHECK_FALSE(vertex.empty());
}

TEST_CASE("material parameters: the defines spell the block and the slots in HLSL for an HLSL template")
{
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    const rendering_engine::gpu::shader_defines defines =
        rendering_engine::material_declaration_defines(layout,
                                                       {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""}},
                                                       2,
                                                       rendering_engine::gpu::shader_language::hlsl);
    CHECK(define_value(defines, "AE_MATERIAL_PARAMS") == "float4 tint; float speed;");
    const std::string textures = define_value(defines, "AE_MATERIAL_TEXTURES");
    CHECK(textures.find("[[vk::binding(4, 2)]] Texture2D ae_texture_albedo;") != std::string::npos);
    CHECK(textures.find("[[vk::binding(36, 2)]] SamplerState ae_sampler_albedo;") != std::string::npos);
}

TEST_CASE("material parameters: an HLSL shader reads the declarations through the per-material macros either way")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const rendering_engine::material_parameter_layout layout = rendering_engine::layout_material_parameters(
        {{"tint", material_parameter_type::float4, {}}, {"speed", material_parameter_type::float1, {}}});
    const std::string_view source =
        "#include \"include/per_draw.hlsli\"\n"
        "#include \"include/per_material.hlsli\"\n"
        "struct varyings\n"
        "{\n"
        "    float4 position : SV_Position;\n"
        "    [[vk::location(0)]] float2 uv : TEXCOORD0;\n"
        "    AE_MATERIAL_SLOT_VARYING\n"
        "};\n"
        "varyings vs_main([[vk::location(0)]] float3 position : POSITION,\n"
        "                 uint instance : SV_InstanceID)\n"
        "{\n"
        "    DrawData draw = draw_record(instance);\n"
        "    varyings output;\n"
        "    ae_material_vertex(draw, output);\n"
        "    output.position = mul(draw.modelMatrix,\n"
        "                          float4(position * material_param(speed), 1.0));\n"
        "    output.uv = position.xy;\n"
        "    return output;\n"
        "}\n"
        "float4 ps_main(varyings input) : SV_Target0\n"
        "{\n"
        "    ae_material_fragment(input);\n"
        "    float4 albedo = material_texture_2d(albedo).Sample(material_sampler(albedo),\n"
        "                                                       input.uv * material_param(speed));\n"
        "    float4 sky = material_texture_cube(sky).Sample(material_sampler(sky), float3(input.uv, 1.0));\n"
        "    return albedo * sky * material_param(tint);\n"
        "}\n";
    for (const bool by_index : {false, true})
    {
        CAPTURE(by_index);
        rendering_engine::gpu::shader_compile_options options{};
        options.name = "material parameters hlsl test";
        options.defines = rendering_engine::material_declaration_defines(
            layout,
            {{"albedo", rendering_engine::gpu::texture_dimension::d2, ""},
             {"sky", rendering_engine::gpu::texture_dimension::cube, ""}},
            2,
            rendering_engine::gpu::shader_language::hlsl);
        if (by_index)
        {
            options.defines.emplace_back("AE_MATERIAL_BY_INDEX", "");
        }
        CHECK_FALSE(
            rendering_engine::gpu::compile_hlsl_to_spirv(source, rendering_engine::gpu::shader_stage::fragment, options)
                .empty());
        CHECK_FALSE(
            rendering_engine::gpu::compile_hlsl_to_spirv(source, rendering_engine::gpu::shader_stage::vertex, options)
                .empty());
    }
}

TEST_CASE("material parameters: a template descriptor is checked before it builds")
{
    CHECK_FALSE(rendering_engine::validate_material_template(valid_descriptor()).has_value());

    rendering_engine::material_template_descriptor unnamed = valid_descriptor();
    unnamed.name.clear();
    CHECK(rendering_engine::validate_material_template(unnamed).has_value());

    rendering_engine::material_template_descriptor no_shader = valid_descriptor();
    no_shader.fragment_shader.path.clear();
    CHECK(rendering_engine::validate_material_template(no_shader).has_value());

    rendering_engine::material_template_descriptor both = valid_descriptor();
    both.material_layout.entries.push_back(
        {rendering_engine::gpu::shader_bindings::material_params, rendering_engine::gpu::binding_kind::uniform_buffer});
    CHECK(rendering_engine::validate_material_template(both).has_value());

    rendering_engine::material_template_descriptor prewarm = valid_descriptor();
    prewarm.prewarm = {{"SCROLL", "USE_ALBEDO_MAP"}};
    CHECK_FALSE(rendering_engine::validate_material_template(prewarm).has_value());
    prewarm.prewarm = {{"FLICKER"}};
    CHECK(rendering_engine::validate_material_template(prewarm).has_value());
}

TEST_CASE("material parameters: a named vertex format gives the layout the built-in materials read")
{
    using assets::vertex_format;
    const std::optional<rendering_engine::material_vertex_input> full =
        rendering_engine::material_vertex_layout(vertex_format::position_uv_normal_tangent);
    REQUIRE(full.has_value());
    REQUIRE(full->layout.attributes.size() == 4);
    CHECK(full->layout.attributes[1].location == 1);
    CHECK(full->layout.attributes[1].offset == 12);
    CHECK(full->layout.attributes[2].offset == 20);
    CHECK(full->layout.attributes[3].components == 4);
    CHECK(full->layout.attributes[3].offset == 32);
    CHECK(full->tangent_location == 3);
    CHECK(full->without_tangents == vertex_format::position_uv_normal);

    const std::optional<rendering_engine::material_vertex_input> plain =
        rendering_engine::material_vertex_layout(vertex_format::position_uv);
    REQUIRE(plain.has_value());
    CHECK(plain->layout.attributes.size() == 2);
    CHECK(plain->tangent_location == rendering_engine::material_template_descriptor::no_tangent_location);
    CHECK(plain->without_tangents == vertex_format::position_uv);

    CHECK_FALSE(rendering_engine::material_vertex_layout(vertex_format::custom).has_value());
    CHECK_FALSE(rendering_engine::material_vertex_layout(vertex_format::position_uv_normal_tangent_skin).has_value());
}
