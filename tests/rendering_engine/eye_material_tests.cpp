// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <string>

#include <assets/material_graph.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/shader_library_generators.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/eye_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_graph_template.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/subsurface_profiles.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::eye_geometry;

    eye_geometry human_eye()
    {
        // A human eye in millimetres: a 12 mm eyeball, the iris 6 mm across
        // its axis and 2.5 mm behind the cornea's pole.
        eye_geometry geometry;
        geometry.eyeball_radius = 12.0f;
        geometry.iris_radius = 6.0f;
        geometry.iris_depth = 2.5f;
        geometry.ior = 1.376f;
        return geometry;
    }

    // Where a ray parallel to the eye's axis, at height h above it in the
    // XZ plane, meets the iris plane, worked out in the plane by angles
    // alone: the sphere's point at that height from the circle's equation,
    // the incidence angle off its radius, Snell's law in its scalar form,
    // and the bent ray's descent to the plane.
    float analytic_parallel_hit(const eye_geometry& g, float h)
    {
        const float axial = std::sqrt(g.eyeball_radius * g.eyeball_radius - h * h);
        const float incidence = std::asin(h / g.eyeball_radius);
        const float refraction = std::asin(std::sin(incidence) / g.ior);
        // The bent ray turns from the axis toward it by the difference.
        const float tilt = incidence - refraction;
        const float drop = axial - (g.eyeball_radius - g.iris_depth);
        return h - std::tan(tilt) * drop;
    }
} // namespace

TEST_CASE("eye refraction: a ray along the axis passes the pole unbent to the iris's centre")
{
    const eye_geometry g = human_eye();
    const std::optional<math::vec3> hit =
        rendering_engine::eye_refracted_iris_point(g, math::vec3{12.0f, 0.0f, 0.0f}, math::vec3{100.0f, 0.0f, 0.0f});
    REQUIRE(hit.has_value());
    CHECK(hit->y == doctest::Approx(0.0f));
    CHECK(hit->z == doctest::Approx(0.0f));
    CHECK(hit->x == doctest::Approx(9.5f));
    CHECK(rendering_engine::eye_iris_plane(g) == doctest::Approx(9.5f));
}

TEST_CASE("eye refraction: parallel rays bend toward the axis as Snell's law in the plane says")
{
    const eye_geometry g = human_eye();
    for (const float h : {0.5f, 2.0f, 3.5f, 5.0f, 5.9f})
    {
        CAPTURE(h);
        // A ray from far in front, parallel to the axis: where it meets the
        // sphere, by the ray-sphere intersection.
        const math::vec3 origin{1000.0f, 0.0f, h};
        const std::optional<math::vec3> surface =
            rendering_engine::eye_surface_point(g, origin, math::vec3{-1.0f, 0.0f, 0.0f});
        REQUIRE(surface.has_value());
        CHECK(surface->z == doctest::Approx(h));
        CHECK(surface->x == doctest::Approx(std::sqrt(144.0f - h * h)));

        const std::optional<math::vec3> hit = rendering_engine::eye_refracted_iris_point(g, *surface, origin);
        REQUIRE(hit.has_value());
        CHECK(hit->y == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(hit->x == doctest::Approx(9.5f));
        CHECK(hit->z == doctest::Approx(analytic_parallel_hit(g, h)).epsilon(1e-3));
        // The cornea pulls every such ray toward the axis.
        CHECK(hit->z < h);
    }
}

TEST_CASE("eye refraction: an oblique ray obeys Snell's law in its own plane")
{
    const eye_geometry g = human_eye();
    const math::vec3 origin{60.0f, 40.0f, -25.0f};
    const math::vec3 aim = math::vec3{11.8f, 1.5f, 0.8f} - origin;
    const std::optional<math::vec3> surface = rendering_engine::eye_surface_point(g, origin, aim);
    REQUIRE(surface.has_value());
    CHECK(math::length(*surface) == doctest::Approx(12.0f));

    const std::optional<math::vec3> hit = rendering_engine::eye_refracted_iris_point(g, *surface, origin);
    REQUIRE(hit.has_value());
    CHECK(hit->x == doctest::Approx(9.5f));

    const math::vec3 n = math::normalize(*surface);
    const math::vec3 incoming = math::normalize(*surface - origin);
    const math::vec3 bent = math::normalize(*hit - *surface);
    // sin(incidence) = ior * sin(refraction), the sines as the lengths of
    // the cross products with the normal.
    CHECK(math::length(math::cross(n, incoming)) ==
          doctest::Approx(g.ior * math::length(math::cross(n, bent))).epsilon(1e-4));
    // The incoming ray, the bent ray and the normal share one plane.
    CHECK(math::dot(math::cross(n, incoming), bent) == doctest::Approx(0.0f).epsilon(1e-4));
}

TEST_CASE("eye refraction: a point facing away, or a ray that cannot reach the iris, meets nothing")
{
    const eye_geometry g = human_eye();
    CHECK_FALSE(
        rendering_engine::eye_refracted_iris_point(g, math::vec3{12.0f, 0.0f, 0.0f}, math::vec3{-100.0f, 0.0f, 0.0f})
            .has_value());
    CHECK_FALSE(
        rendering_engine::eye_refracted_iris_point(g, math::vec3{0.0f, 12.0f, 0.0f}, math::vec3{0.0f, 100.0f, 0.0f})
            .has_value());
    CHECK_FALSE(rendering_engine::eye_surface_point(g, math::vec3{100.0f, 0.0f, 20.0f}, math::vec3{-1.0f, 0.0f, 0.0f})
                    .has_value());
}

TEST_CASE("eye refraction: the apparent point of the pupil's centre leads its refracted ray back to it")
{
    const eye_geometry g = human_eye();
    for (const math::vec3 view :
         {math::vec3{80.0f, 0.0f, 0.0f}, math::vec3{70.0f, 30.0f, 0.0f}, math::vec3{60.0f, -20.0f, 35.0f}})
    {
        CAPTURE(view.x);
        CAPTURE(view.y);
        const std::optional<math::vec3> apparent =
            rendering_engine::eye_apparent_iris_point(g, math::vec2{0.0f, 0.0f}, view);
        REQUIRE(apparent.has_value());
        CHECK(math::length(*apparent) == doctest::Approx(12.0f));
        const std::optional<math::vec3> hit = rendering_engine::eye_refracted_iris_point(g, *apparent, view);
        REQUIRE(hit.has_value());
        CHECK(std::abs(hit->y) < 1e-3f);
        CHECK(std::abs(hit->z) < 1e-3f);

        // Seen from the side, the cornea lifts the pupil toward its surface,
        // as if the iris lay shallower: it appears nearer the eye's axis than
        // where the straight line from the view to the pupil's centre
        // crosses the sphere.
        const std::optional<math::vec3> straight =
            rendering_engine::eye_surface_point(g, view, math::vec3{9.5f, 0.0f, 0.0f} - view);
        REQUIRE(straight.has_value());
        const math::vec2 side{view.y, view.z};
        if (math::length(side) > 0.0f)
        {
            const math::vec2 toward = math::normalize(side);
            CHECK(apparent->y * toward.x + apparent->z * toward.y < straight->y * toward.x + straight->z * toward.y);
        }
    }
}

TEST_CASE("eye parameters: the look packs into the template's parameters, clamped to what draws")
{
    rendering_engine::eye_look look;
    look.geometry = human_eye();
    look.iris_color = math::vec3{0.1f, 0.4f, 0.2f};
    look.pupil_size = 0.5f;
    look.iris_concavity = 0.8f;
    look.limbus_width = 0.2f;
    look.limbus_darkness = 0.6f;
    look.iris_map_pupil = 0.25f;
    look.sclera_color = math::vec3{0.9f, 0.85f, 0.8f};
    look.sclera_roughness = 0.4f;
    look.scatter_color = math::vec3{1.0f, 0.5f, 0.3f};
    look.scatter_radius = 0.003f;
    look.cornea_roughness = 0.05f;
    look.wetness = 0.9f;

    const auto values = rendering_engine::eye_parameter_values(look, 7);
    namespace names = rendering_engine::eye_material_names;
    CHECK(values[0].first == names::shape);
    CHECK(values[0].second == math::vec4{12.0f, 6.0f, 2.5f, 1.376f});
    CHECK(values[1].first == names::iris);
    CHECK(values[1].second == math::vec4{0.1f, 0.4f, 0.2f, 0.5f});
    CHECK(values[2].first == names::iris_detail);
    CHECK(values[2].second == math::vec4{0.8f, 0.2f, 0.6f, 0.25f});
    CHECK(values[3].first == names::sclera);
    CHECK(values[3].second == math::vec4{0.9f, 0.85f, 0.8f, 0.4f});
    CHECK(values[4].first == names::scatter);
    CHECK(values[4].second == math::vec4{1.0f, 0.5f, 0.3f, 0.003f});
    CHECK(values[5].first == names::cornea);
    CHECK(values[5].second == math::vec4{0.05f, 0.9f, 7.0f, 0.0f});

    // Out of range: an iris larger than the eyeball, a refraction index
    // below 1, colours and shares outside 0 to 1, a value that is not a
    // number.
    rendering_engine::eye_look wild;
    wild.geometry.eyeball_radius = 2.0f;
    wild.geometry.iris_radius = 5.0f;
    wild.geometry.iris_depth = -1.0f;
    wild.geometry.ior = 0.5f;
    wild.iris_color = math::vec3{2.0f, -1.0f, std::nanf("")};
    wild.pupil_size = 3.0f;
    wild.iris_map_pupil = 1.0f;
    wild.scatter_radius = -1.0f;
    const auto clamped = rendering_engine::eye_parameter_values(wild);
    CHECK(clamped[0].second == math::vec4{2.0f, 2.0f, 0.0f, 1.0f});
    CHECK(clamped[1].second == math::vec4{1.0f, 0.0f, 0.0f, 1.0f});
    CHECK(clamped[2].second.w == doctest::Approx(0.95f));
    CHECK(clamped[4].second.w == 0.0f);

    rendering_engine::eye_occlusion_look occlusion;
    occlusion.strength = 0.5f;
    occlusion.lid_extent = 0.3f;
    occlusion.corner_extent = 0.2f;
    occlusion.falloff = 3.0f;
    CHECK(rendering_engine::eye_occlusion_parameter_value(occlusion) == math::vec4{0.5f, 0.3f, 0.2f, 3.0f});
    occlusion.strength = 4.0f;
    occlusion.lid_extent = 0.0f;
    occlusion.falloff = -2.0f;
    const math::vec4 held = rendering_engine::eye_occlusion_parameter_value(occlusion);
    CHECK(held.x == 1.0f);
    CHECK(held.y > 0.0f);
    CHECK(held.w > 0.0f);
}

TEST_CASE("eye material: the templates draw an opaque eye and a multiplied occlusion shell")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::eye_material_template(rendering_engine::gpu::bind_group_layout{});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());
    CHECK_FALSE(descriptor.mesh_stage);
    CHECK(descriptor.textures.size() == 5);

    CHECK(library.find_template("eye") == nullptr);
    const std::shared_ptr<rendering_engine::material_template> tmpl = rendering_engine::eye_material_template(library);
    REQUIRE(tmpl != nullptr);
    CHECK(rendering_engine::eye_material_template(library) == tmpl);

    const uint32_t profiles_before = rendering_engine::standard_subsurface_profiles().count();
    {
        std::unique_ptr<rendering_engine::material> eye = library.create_material("eye");
        REQUIRE(eye != nullptr);
        auto* typed = dynamic_cast<rendering_engine::eye_material*>(eye.get());
        REQUIRE(typed != nullptr);
        CHECK_FALSE(eye->params().transparent);
        CHECK(eye->required_vertex_format() == assets::vertex_format::position_uv_normal);
        CHECK(eye->pipeline().valid());
        // The default look scatters, so the sclera holds a profile.
        CHECK(typed->subsurface_profile() != 0);
        CHECK(eye->parameter("cornea")->z == doctest::Approx(static_cast<float>(typed->subsurface_profile())));

        rendering_engine::eye_look look;
        look.pupil_size = 0.6f;
        look.iris_color = math::vec3{0.3f, 0.2f, 0.1f};
        look.scatter_radius = 0.0f;
        rendering_engine::set_eye_look(*eye, look);
        CHECK(eye->parameter("iris")->w == doctest::Approx(0.6f));
        CHECK(eye->parameter("iris")->x == doctest::Approx(0.3f));
        CHECK(typed->subsurface_profile() == 0);
        CHECK(eye->parameter("cornea")->z == 0.0f);
        CHECK(typed->look() == look);
        CHECK(device.pipeline_errors().empty());
    }
    CHECK(rendering_engine::standard_subsurface_profiles().count() == profiles_before);

    const std::shared_ptr<rendering_engine::material_template> shell =
        rendering_engine::eye_occlusion_material_template(library);
    REQUIRE(shell != nullptr);
    CHECK_FALSE(shell->has_shadow_caster());
    {
        std::unique_ptr<rendering_engine::material> occlusion = library.create_material("eye_occlusion");
        REQUIRE(occlusion != nullptr);
        CHECK(occlusion->params().transparent);
        CHECK_FALSE(occlusion->params().depth_write);
        CHECK(occlusion->params().blending == rendering_engine::blend_mode::multiply);
        CHECK(occlusion->pipeline().valid());
        rendering_engine::eye_occlusion_look look;
        look.strength = 0.25f;
        rendering_engine::set_eye_occlusion_look(*occlusion, look);
        CHECK(occlusion->parameter("occlusion")->x == doctest::Approx(0.25f));
        CHECK(device.pipeline_errors().empty());
    }
    library.quit();
}

TEST_CASE("eye look settings: each setting of the look is named once, by its width")
{
    rendering_engine::eye_look look;
    const auto names = rendering_engine::eye_look_setting_names();
    CHECK(names.size() == 16);
    for (const std::string_view name : names)
    {
        CAPTURE(name);
        const uint32_t width = rendering_engine::eye_look_setting_width(name);
        CHECK((width == 1 || width == 3));
        CHECK(rendering_engine::set_eye_look_setting(look, name, math::vec4{0.25f, 0.5f, 0.75f, 1.0f}));
        const std::optional<math::vec4> read = rendering_engine::eye_look_setting(look, name);
        REQUIRE(read.has_value());
        CHECK(read->x == 0.25f);
        if (width == 3)
        {
            CHECK(read->z == 0.75f);
        }
    }
    CHECK(look.pupil_size == 0.25f);
    CHECK(look.geometry.ior == 0.25f);
    CHECK(look.iris_color == math::vec3{0.25f, 0.5f, 0.75f});
    CHECK(rendering_engine::eye_look_setting_width("albedo") == 0);
    CHECK_FALSE(rendering_engine::set_eye_look_setting(look, "albedo", math::vec4{1.0f}));
    CHECK_FALSE(rendering_engine::eye_look_setting(look, "albedo").has_value());
}

namespace
{
    namespace gpu = rendering_engine::gpu;

    // An eye graph whose iris is a ring pattern read at its iris_uv node and
    // whose pupil and sclera are parameters of its own.
    constexpr std::string_view ringed_eye_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "ringed_eye",
        "shading_model": "eye",
        "nodes": [
            { "id": "uv", "type": "iris_uv" },
            { "id": "centred", "type": "subtract", "inputs": { "a": "uv", "b": 0.5 } },
            { "id": "radius", "type": "length", "inputs": { "x": "centred" } },
            { "id": "rings", "type": "multiply", "inputs": { "a": "radius", "b": 40 } },
            { "id": "wave", "type": "sin", "inputs": { "x": "rings" } },
            { "id": "shade", "type": "lerp", "inputs": { "a": 0.6, "b": 1.0, "t": "wave" } },
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float3", "default": [0.2, 0.4, 0.3] },
            { "id": "iris_color", "type": "multiply", "inputs": { "a": "tint", "b": "shade" } },
            { "id": "dilation", "type": "parameter", "name": "dilation", "value_type": "float", "default": 0.4 },
            { "id": "veins", "type": "texture", "slot": "veins", "keyword": "USE_VEINS" },
            { "id": "sclera", "type": "keyword_switch", "keyword": "USE_VEINS",
              "inputs": { "on": "veins.rgb", "off": [0.85, 0.8, 0.78] } }
        ],
        "output": { "iris_color": "iris_color", "pupil_size": "dilation", "base_color": "sclera", "roughness": 0.4 }
    })";
} // namespace

TEST_CASE("eye material graph: the generated shader compiles to SPIR-V and DXIL and its instances are eyes")
{
    namespace shader_library = rendering_engine::gpu::shader_library;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    shader_library::register_generator(assets::material_graph_shader_extension,
                                       assets::material_graph_extension,
                                       assets::material_graph_shader_source);
    REQUIRE(core::default_vfs().mount_count() == 0);
    tests::temporary_directory directory;
    core::default_vfs().mount_directory(directory.path());
    const std::string path = "game/ringed_eye.matgraph.hlsl";
    (void)directory.write_file(std::string{shader_library::asset_directory} + "game/ringed_eye.matgraph.json",
                               ringed_eye_graph);
    shader_library::refresh(path);

    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        assets::generate_material_graph(ringed_eye_graph, "game/ringed_eye.matgraph.json", error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::material_graph_template(*shader, path, {});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());
    CHECK_FALSE(descriptor.mesh_stage);
    CHECK(descriptor.shadow_caster.path.empty());
    const gpu::shader_defines declarations = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters(descriptor.parameters), descriptor.textures, 2);

    using rendering_engine::material_keyword;
    for (const bool by_index : {false, true})
    {
        for (const uint64_t keywords : {uint64_t{0},
                                        rendering_engine::keyword_bit(material_keyword::has_tangents),
                                        rendering_engine::keyword_bit(material_keyword::wireframe)})
        {
            for (const bool prepass : {false, true})
            {
                gpu::shader_defines defines = rendering_engine::keyword_defines(keywords, declarations);
                defines.emplace_back("USE_VEINS", "");
                if (by_index)
                {
                    defines.emplace_back("AE_MATERIAL_BY_INDEX", "");
                }
                if (prepass)
                {
                    defines.emplace_back("AE_SURFACE_PREPASS", "");
                }
                CAPTURE(by_index);
                CAPTURE(keywords);
                CAPTURE(prepass);
                for (const gpu::shader_stage stage : {gpu::shader_stage::vertex, gpu::shader_stage::fragment})
                {
                    CHECK_FALSE(gpu::compile_library_shader(path, stage, defines).empty());
                    CHECK_FALSE(gpu::compile_library_shader(path, stage, defines, gpu::shader_target::dxil).empty());
                }
            }
        }
    }

    // The built-in eye compiles to DXIL as well, maps and all.
    const rendering_engine::material_template_descriptor builtin =
        rendering_engine::eye_material_template(gpu::bind_group_layout{});
    const gpu::shader_defines builtin_declarations = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters(builtin.parameters), builtin.textures, 2);
    gpu::shader_defines mapped = builtin_declarations;
    mapped.emplace_back("IRIS_MAP", "");
    mapped.emplace_back("SCLERA_MAP", "");
    for (const gpu::shader_stage stage : {gpu::shader_stage::vertex, gpu::shader_stage::fragment})
    {
        CHECK_FALSE(gpu::compile_library_shader("materials/eye.hlsl", stage, mapped, gpu::shader_target::dxil).empty());
    }

    core::default_vfs().unmount_all();
    shader_library::refresh(path);
    (void)shader_library::changed_asset_paths();
}

TEST_CASE("eye material graph: the library registers an eye graph whose instances hold the look")
{
    namespace shader_library = rendering_engine::gpu::shader_library;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    REQUIRE(core::default_vfs().mount_count() == 0);
    tests::temporary_directory directory;
    core::default_vfs().mount_directory(directory.path());
    (void)directory.write_file(std::string{shader_library::asset_directory} + "game/ringed_eye.matgraph.json",
                               ringed_eye_graph);
    {
        rendering_engine::gpu::backend::null::null_device device;
        tests::material_layouts layouts{device};
        rendering_engine::material_library library;
        layouts.init(library);
        const std::shared_ptr<rendering_engine::material_template> tmpl =
            library.register_graph("game/ringed_eye.matgraph.json");
        REQUIRE(tmpl != nullptr);
        std::unique_ptr<rendering_engine::material> instance = library.create_material(tmpl->name());
        REQUIRE(instance != nullptr);
        auto* eye = dynamic_cast<rendering_engine::eye_material*>(instance.get());
        REQUIRE(eye != nullptr);
        CHECK(eye->subsurface_profile() != 0);
        CHECK(instance->parameter("eye_shape")->x ==
              doctest::Approx(rendering_engine::eye_look{}.geometry.eyeball_radius));
        CHECK(instance->parameter("dilation")->x == doctest::Approx(0.4f));
        CHECK(instance->pipeline().valid());
        CHECK(device.pipeline_errors().empty());
        instance.reset();
        library.quit();
    }
    core::default_vfs().unmount_all();
    shader_library::refresh("game/ringed_eye.matgraph.hlsl");
    (void)shader_library::changed_asset_paths();
}
