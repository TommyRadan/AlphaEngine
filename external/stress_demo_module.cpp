// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/log.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// A GPU-driven scene at scale: 65,536 boxes and balls on a 256 x 256 grid
// ahead of the fly camera (+X), drawn as 64 instanced meshes of 32 x 32
// instances each, lit and shadowed through the standard material (each
// chunk with an instance of its own, tinted per instance) by a
// shadow-casting sun, point light and spot light. Each chunk is one proxy
// with its own bounds, so the spatial index drops the chunks out of view;
// the scene pass culls the instances of the rest one by one on the GPU, and
// the shadow passes draw every chunk each of their views reaches. The CPU's
// work per frame follows the number of chunks, not of instances.

namespace
{
    namespace math = core::math;

    constexpr uint32_t chunk_side = 32;
    constexpr uint32_t chunks_per_side = 8;
    constexpr uint32_t boxes_per_chunk = chunk_side * chunk_side;
    constexpr float spacing = 0.5f;
    constexpr float box_size = 0.3f;
    constexpr float floor_height = -4.0f;
    constexpr float forward_offset = 2.0f;

    // A stable pseudo-random value in [0, 1) per (cell, salt).
    float hash01(uint32_t cell, uint32_t salt)
    {
        uint32_t x = cell * 747796405u + salt * 2891336453u;
        x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
        x = (x >> 22u) ^ x;
        return static_cast<float>(x & 0xffffffu) / 16777216.0f;
    }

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

        // A lit material for instanced geometry, tinted per instance.
        rendering_engine::standard_material* make_instanced(float roughness, float metalness)
        {
            rendering_engine::standard_material* material = make(assets::color{255, 255, 255, 255}, roughness);
            material->set_metalness(metalness);
            material->set_instanced(true);
            return material;
        }

    private:
        std::vector<std::unique_ptr<rendering_engine::standard_material>> m_materials;
    };
} // namespace

GAME_MODULE(stress_demo)
{
    auto& cache = *services.assets;
    auto box_mesh =
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 1.0f, .height = 1.0f, .depth = 1.0f});
    auto ball_mesh = cache.get_or_create_mesh(assets::mesh_generators::cubed_sphere{.subdivisions = 3});

    runtime::node& demo = scene.create_node("stress_demo");
    const float side = static_cast<float>(chunk_side * chunks_per_side) * spacing;
    const math::vec3 origin{forward_offset, -side * 0.5f, floor_height};

    auto* materials = runtime::add_behavior<material_owner>(demo);
    if (materials == nullptr)
    {
        return;
    }
    runtime::node& ground = scene.create_node("floor", &demo);
    ground.transform.set_position(origin + math::vec3{side * 0.5f, side * 0.5f, 0.0f});
    ground.add_component(runtime::mesh_component{
        materials->make(assets::color{120, 120, 125, 255}, 0.6f),
        cache.get_or_create_mesh(assets::mesh_generators::plane{.width = side + 8.0f, .height = side + 8.0f})});

    for (uint32_t chunk_x = 0; chunk_x < chunks_per_side; ++chunk_x)
    {
        for (uint32_t chunk_y = 0; chunk_y < chunks_per_side; ++chunk_y)
        {
            // A chunk of boxes or of balls, alternately, each chunk with a
            // material of its own: every chunk draws with one variant of
            // the standard template, so their draws share every binding.
            const bool balls = (chunk_x + chunk_y) % 2 == 1;
            rendering_engine::standard_material* material = materials->make_instanced(
                0.35f + 0.5f * hash01(chunk_x * chunks_per_side + chunk_y, 4), balls ? 0.6f : 0.0f);
            auto boxes = std::make_unique<rendering_engine::instanced_mesh>(*services.gpu, material, boxes_per_chunk);
            boxes->set_geometry(balls ? ball_mesh : box_mesh);
            for (uint32_t i = 0; i < chunk_side; ++i)
            {
                for (uint32_t j = 0; j < chunk_side; ++j)
                {
                    const uint32_t gx = chunk_x * chunk_side + i;
                    const uint32_t gy = chunk_y * chunk_side + j;
                    const uint32_t cell = gx * chunk_side * chunks_per_side + gy;
                    // A box is a unit cube stretched up; a ball a unit sphere
                    // as wide as a box.
                    const float height = balls ? box_size : box_size * (1.0f + 3.0f * hash01(cell, 1));
                    const float scale = balls ? box_size * 0.5f : box_size;
                    const math::vec3 position = origin + math::vec3{(static_cast<float>(gx) + 0.5f) * spacing,
                                                                    (static_cast<float>(gy) + 0.5f) * spacing,
                                                                    height * 0.5f};
                    const uint32_t index = i * chunk_side + j;
                    boxes->set_instance_transform(index,
                                                  math::translate(position) *
                                                      math::scale(math::vec3{scale, scale, balls ? scale : height}));
                    const float tone = hash01(cell, 2);
                    boxes->set_instance_color(index,
                                              assets::color{static_cast<uint8_t>(80 + 150 * tone),
                                                            static_cast<uint8_t>(120 + 80 * hash01(cell, 3)),
                                                            static_cast<uint8_t>(200 - 120 * tone),
                                                            255});
                }
            }
            scene.create_node({}, &demo).add_component(runtime::renderable_component{std::move(boxes)});
        }
    }

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.2f;
    scene.create_node("ambient", &demo).add_component(runtime::light_component{std::move(ambient)});

    auto sun_light = std::make_unique<rendering_engine::directional_light>();
    sun_light->color = math::vec3{1.0f, 0.96f, 0.88f};
    sun_light->intensity = 0.9f;
    sun_light->cast_shadow = true;
    runtime::node& sun = scene.create_node("sun", &demo);
    sun.look_at(sun.world_position() + math::vec3{0.5f, 0.4f, -0.7f});
    sun.add_component(runtime::light_component{std::move(sun_light)});

    auto lamp_light = std::make_unique<rendering_engine::point_light>();
    lamp_light->color = math::vec3{1.0f, 0.6f, 0.3f};
    lamp_light->intensity = 4.0f;
    lamp_light->range = 10.0f;
    lamp_light->cast_shadow = true;
    runtime::node& lamp = scene.create_node("lamp", &demo);
    lamp.transform.set_position(origin + math::vec3{side * 0.25f, side * 0.5f, 3.0f});
    lamp.add_component(runtime::light_component{std::move(lamp_light)});

    auto spot = std::make_unique<rendering_engine::spot_light>();
    spot->color = math::vec3{0.4f, 0.7f, 1.0f};
    spot->intensity = 6.0f;
    spot->range = 20.0f;
    spot->cast_shadow = true;
    runtime::node& spot_node = scene.create_node("spot", &demo);
    spot_node.transform.set_position(origin + math::vec3{side * 0.1f, side * 0.25f, 8.0f});
    spot_node.look_at(origin + math::vec3{side * 0.3f, side * 0.35f, 0.0f});
    spot_node.add_component(runtime::light_component{std::move(spot)});

    LOG_INF("stress_demo_module: %u instances in %u instanced meshes",
            boxes_per_chunk * chunks_per_side * chunks_per_side,
            chunks_per_side * chunks_per_side);
}
