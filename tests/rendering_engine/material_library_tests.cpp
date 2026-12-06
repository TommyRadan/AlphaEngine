// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>

#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/passes/scene_pass.hpp>
#include <tests/support/null_device.hpp>
#include <tests/support/test_support.hpp>

namespace gpu = rendering_engine::gpu;

namespace
{
    // A material library on a device with no GPU behind it, against the
    // scene pass's and the UI pass's per-frame layouts, as the renderer
    // brings it up.
    struct library_fixture
    {
        library_fixture()
            : scene{device, nullptr, nullptr, 0, 1, false},
              ui_layout{device.create_bind_group_layout(rendering_engine::ui_material::frame_layout_descriptor())}
        {
            library.init(device, scene.frame_bind_group_layout(), ui_layout);
        }

        ~library_fixture()
        {
            library.quit();
            device.destroy(ui_layout);
        }

        library_fixture(const library_fixture&) = delete;
        library_fixture& operator=(const library_fixture&) = delete;
        library_fixture(library_fixture&&) = delete;
        library_fixture& operator=(library_fixture&&) = delete;

        tests::null_device device;
        rendering_engine::scene_pass scene;
        gpu::bind_group_layout ui_layout;
        rendering_engine::material_library library;
    };
} // namespace

TEST_CASE("material library: the standard material builds its pipelines against the layouts its shaders bind")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    library_fixture fixture;

    std::unique_ptr<rendering_engine::material> standard = fixture.library.create_material("standard");
    REQUIRE(standard != nullptr);
    CHECK(standard->pipeline().valid());
    CHECK(standard->pipeline(/*mirrored=*/true).valid());
    CHECK(fixture.device.pipeline_errors().empty());

    // The device holds a pipeline to the shaders' bindings as a backend
    // does: the standard material's stages without the layouts they bind
    // are refused.
    gpu::shader_variant vertex = standard->get_template_handle()->descriptor().vertex_shader;
    const gpu::shader_module module =
        gpu::create_library_shader_module(fixture.device, vertex, gpu::shader_stage::vertex);
    REQUIRE(module.valid());
    gpu::pipeline_descriptor bare{};
    bare.vertex_shader = module;
    CHECK_FALSE(fixture.device.create_pipeline(bare).valid());
    CHECK(fixture.device.pipeline_errors().size() == 1);
    fixture.device.destroy(module);
}
