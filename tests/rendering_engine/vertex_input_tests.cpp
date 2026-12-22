// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/vertex.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <rendering_engine/gpu/vertex_input.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    gpu::vertex_attribute attribute(uint32_t location, uint32_t components, uint32_t offset)
    {
        return gpu::vertex_attribute{location, components, gpu::scalar_type::float32, offset};
    }

    // An interleaved position, UV and normal record in slot 0, and a
    // per-instance colour in slot 1.
    std::vector<gpu::vertex_buffer_layout> mesh_and_instance_layouts()
    {
        gpu::vertex_buffer_layout mesh;
        mesh.stride = 32;
        mesh.attributes = {attribute(0, 3, 0), attribute(1, 2, 12), attribute(2, 3, 20)};
        gpu::vertex_buffer_layout instance;
        instance.stride = 16;
        instance.step_mode = gpu::vertex_step_mode::instance;
        instance.attributes = {attribute(3, 4, 0)};
        return {mesh, instance};
    }

    std::vector<uint32_t> locations_of(const gpu::vertex_buffer_layout& layout)
    {
        std::vector<uint32_t> locations;
        for (const gpu::vertex_attribute& a : layout.attributes)
        {
            locations.push_back(a.location);
        }
        return locations;
    }

    // The vertex stage of the native consumer game's "consumer_glow"
    // material, a game's content shader, which declares a UV it never reads.
    std::vector<uint32_t> compile_glow_vertex(gpu::shader_target target)
    {
        const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
        const std::string source =
            tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "consumer" / "native_game" /
                             "content" / "shaders" / "consumer" / "glow.hlsl");
        REQUIRE_FALSE(source.empty());
        gpu::shader_compile_options options;
        options.name = "consumer/glow.hlsl";
        options.defines = {
            {"AE_MATERIAL_SET", "2"}, {"AE_MATERIAL_PARAMS", "float4 color;"}, {"AE_MATERIAL_TEXTURE_WORDS", "1"}};
        return gpu::compile_hlsl(source, gpu::shader_stage::vertex, options, target);
    }
} // namespace

TEST_CASE("vertex input: only the attributes the stage reads are declared, each buffer keeping its stride and step")
{
    const std::vector<gpu::vertex_buffer_layout> layouts = mesh_and_instance_layouts();
    const std::vector<uint32_t> read{3, 0, 2};
    const gpu::vertex_input_selection selection = gpu::select_vertex_input(layouts, read);
    CHECK(selection.problems.empty());
    REQUIRE(selection.buffers.size() == 2);

    CHECK(selection.buffers[0].stride == 32);
    CHECK(selection.buffers[0].step_mode == gpu::vertex_step_mode::vertex);
    REQUIRE(selection.buffers[0].attributes.size() == 2);
    CHECK(selection.buffers[0].attributes[0].location == 0);
    CHECK(selection.buffers[0].attributes[0].offset == 0);
    CHECK(selection.buffers[0].attributes[1].location == 2);
    CHECK(selection.buffers[0].attributes[1].offset == 20);
    CHECK(selection.buffers[0].attributes[1].components == 3);

    CHECK(selection.buffers[1].stride == 16);
    CHECK(selection.buffers[1].step_mode == gpu::vertex_step_mode::instance);
    CHECK(locations_of(selection.buffers[1]) == std::vector<uint32_t>{3});
}

TEST_CASE("vertex input: a slot the stage reads nothing from keeps its stride and step, with no attribute")
{
    const std::vector<gpu::vertex_buffer_layout> layouts = mesh_and_instance_layouts();
    const std::vector<uint32_t> read{0};
    const gpu::vertex_input_selection selection = gpu::select_vertex_input(layouts, read);
    CHECK(selection.problems.empty());
    REQUIRE(selection.buffers.size() == 2);
    CHECK(locations_of(selection.buffers[0]) == std::vector<uint32_t>{0});
    CHECK(selection.buffers[1].stride == 16);
    CHECK(selection.buffers[1].step_mode == gpu::vertex_step_mode::instance);
    CHECK(selection.buffers[1].attributes.empty());

    const gpu::vertex_input_selection nothing = gpu::select_vertex_input(layouts, std::vector<uint32_t>{});
    CHECK(nothing.problems.empty());
    REQUIRE(nothing.buffers.size() == 2);
    CHECK(nothing.buffers[0].stride == 32);
    CHECK(nothing.buffers[0].attributes.empty());
}

TEST_CASE("vertex input: every location the stage reads that no layout declares is named once")
{
    const std::vector<gpu::vertex_buffer_layout> layouts = mesh_and_instance_layouts();
    const std::vector<uint32_t> read{0, 7, 2, 5, 7};
    const gpu::vertex_input_selection selection = gpu::select_vertex_input(layouts, read);
    CHECK(selection.problems == "the vertex stage reads an attribute at location 5, which no vertex buffer layout of "
                                "the pipeline declares\n"
                                "the vertex stage reads an attribute at location 7, which no vertex buffer layout of "
                                "the pipeline declares\n");
    CHECK(gpu::select_vertex_input({}, std::vector<uint32_t>{0}).problems.find("location 0") != std::string::npos);
}

TEST_CASE("vertex input: a vertex stage that skips its format's UV declares no UV from its SPIR-V" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // The format's layout as a material template declares it: the position
    // at 0, the UV at 1 and the normal at 2, with the stride each mesh binds.
    const std::optional<rendering_engine::material_vertex_input> format =
        rendering_engine::material_vertex_layout(assets::vertex_format::position_uv_normal);
    REQUIRE(format.has_value());
    REQUIRE(locations_of(format->layout) == std::vector<uint32_t>{0, 1, 2});
    const std::vector<gpu::vertex_buffer_layout> layouts{format->layout};

    const std::optional<gpu::shader_reflection> reflection =
        gpu::reflect_spirv(compile_glow_vertex(gpu::shader_target::spirv));
    REQUIRE(reflection.has_value());
    CHECK(reflection->input_locations == std::vector<uint32_t>{0, 2});

    const gpu::vertex_input_selection selection = gpu::select_vertex_input(layouts, reflection->input_locations);
    CHECK(selection.problems.empty());
    REQUIRE(selection.buffers.size() == 1);
    CHECK(selection.buffers[0].stride == format->layout.stride);
    REQUIRE(selection.buffers[0].attributes.size() == 2);
    CHECK(selection.buffers[0].attributes[0].location == 0);
    CHECK(selection.buffers[0].attributes[0].offset == format->layout.attributes[0].offset);
    CHECK(selection.buffers[0].attributes[1].location == 2);
    CHECK(selection.buffers[0].attributes[1].offset == format->layout.attributes[2].offset);

    // A format without the normal the stage reads fails, naming it.
    const std::optional<rendering_engine::material_vertex_input> position_uv =
        rendering_engine::material_vertex_layout(assets::vertex_format::position_uv);
    REQUIRE(position_uv.has_value());
    const std::vector<gpu::vertex_buffer_layout> short_layouts{position_uv->layout};
    CHECK(gpu::select_vertex_input(short_layouts, reflection->input_locations).problems.find("location 2") !=
          std::string::npos);
}

TEST_CASE("vertex input: the same stage keeps the UV its DXIL input signature declares" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const std::optional<rendering_engine::material_vertex_input> format =
        rendering_engine::material_vertex_layout(assets::vertex_format::position_uv_normal);
    REQUIRE(format.has_value());
    const std::vector<gpu::vertex_buffer_layout> layouts{format->layout};

    const std::vector<uint32_t> code = compile_glow_vertex(gpu::shader_target::dxil);
    const std::optional<gpu::dxil_code> split = gpu::split_dxil_code(code);
    REQUIRE(split.has_value());
    const std::optional<std::vector<uint32_t>> locations = gpu::dxil_input_locations(split->container);
    REQUIRE(locations.has_value());
    CHECK(*locations == std::vector<uint32_t>{0, 1, 2});

    const gpu::vertex_input_selection selection = gpu::select_vertex_input(layouts, *locations);
    CHECK(selection.problems.empty());
    REQUIRE(selection.buffers.size() == 1);
    CHECK(locations_of(selection.buffers[0]) == std::vector<uint32_t>{0, 1, 2});
}
