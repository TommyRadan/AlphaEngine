// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <memory>
#include <utility>
#include <vector>

// Occlusion culling with a large occluder: a wall stands across the fly
// camera's view eight metres ahead (+X), and a field of 240 boxes stands on
// the floor behind it, every one of them inside the camera frustum and
// hidden by the wall. The CPU's frustum culling keeps them all; the scene pass's GPU
// culling tests them against the depth pyramid of what it drew first (the
// wall and the floor) and draws none of them, which the frame statistics
// show as draws.gpu_culled. Fly over the wall and they come back.

namespace
{
    namespace math = core::math;

    constexpr float floor_height = -1.5f;
    constexpr int columns = 20;
    constexpr int rows = 12;
    constexpr float spacing = 1.3f;

    // Owns the demo's materials for as long as the meshes drawing with them.
    struct material_owner final : runtime::behavior
    {
        rendering_engine::standard_material* make(const assets::color& base, float roughness)
        {
            auto material = services().renderer->create_standard_material();
            material->set_base_color(base);
            material->set_roughness(roughness);
            m_materials.push_back(std::move(material));
            return m_materials.back().get();
        }

    private:
        std::vector<std::unique_ptr<rendering_engine::standard_material>> m_materials;
    };
} // namespace

GAME_MODULE(occlusion_demo)
{
    runtime::node& demo = scene.create_node("occlusion_demo");
    auto* materials = runtime::add_behavior<material_owner>(demo);
    if (materials == nullptr)
    {
        return;
    }
    auto& cache = *services.assets;

    rendering_engine::standard_material* floor_material = materials->make(assets::color{140, 140, 145, 255}, 0.5f);
    rendering_engine::standard_material* wall_material = materials->make(assets::color{190, 120, 90, 255}, 0.7f);
    rendering_engine::standard_material* box_material = materials->make(assets::color{90, 150, 220, 255}, 0.35f);

    runtime::node& ground = scene.create_node("floor", &demo);
    ground.transform.set_position(math::vec3{15.0f, 0.0f, floor_height});
    ground.add_component(runtime::mesh_component{
        floor_material, cache.get_or_create_mesh(assets::mesh_generators::plane{.width = 60.0f, .height = 60.0f})});

    // The occluder: 14 m wide and 4.5 m tall, 8 m ahead of the camera's
    // start, with the floor below it and the sky above.
    runtime::node& wall = scene.create_node("wall", &demo);
    wall.transform.set_position(math::vec3{3.0f, 0.0f, floor_height + 2.25f});
    wall.add_component(runtime::mesh_component{
        wall_material,
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 0.5f, .height = 14.0f, .depth = 4.5f})});

    // The field behind it, every box below and within the wall's outline
    // as the camera sees it from its start.
    auto box_mesh =
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 0.8f, .height = 0.8f, .depth = 0.8f});
    for (int column = 0; column < columns; ++column)
    {
        for (int row = 0; row < rows; ++row)
        {
            runtime::node& box = scene.create_node({}, &demo);
            box.transform.set_position(
                math::vec3{6.0f + spacing * static_cast<float>(column),
                           spacing * (static_cast<float>(row) - static_cast<float>(rows - 1) * 0.5f),
                           floor_height + 0.4f});
            box.add_component(runtime::mesh_component{box_material, box_mesh});
        }
    }

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.25f;
    scene.create_node("ambient", &demo).add_component(runtime::light_component{std::move(ambient)});

    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    sun_light->color = core::math::vec3{1.0f, 0.97f, 0.9f};
    sun_light->intensity = 1.0f;
    runtime::node& sun = scene.create_node("sun", &demo);
    sun.look_at(sun.world_position() + core::math::vec3{0.6f, -0.5f, -0.6f});
    sun.add_component(runtime::light_component{std::move(sun_light)});
}
