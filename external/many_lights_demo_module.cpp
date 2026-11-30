// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

// Clustered forward lighting under load: 160 coloured point lights drifting
// over a hall of pillars and 40 spot lights sweeping its floor, 200 local
// lights in all, under a faint ambient fill and no sun. Each light has a
// range of a few metres, so every pixel is lit by the few lights of its
// light cluster rather than by all 200. The hall lies ahead of the fly
// camera's start (+X), its floor below the eye; the editor's Helpers panel
// shows the clusters' light counts as a heat map.

namespace
{
    namespace math = core::math;

    constexpr int point_light_count = 160;
    constexpr int spot_light_count = 40;

    constexpr float floor_height = -1.5f;
    constexpr float hall_length = 48.0f;
    constexpr float hall_width = 36.0f;
    constexpr math::vec3 hall_centre{hall_length * 0.5f, 0.0f, floor_height};

    // The floor reaches this far behind the hall's near end, under the
    // camera's start, so it fills the bottom of the view.
    constexpr float floor_margin = 12.0f;

    constexpr std::array<math::vec3, 8> palette{math::vec3{1.0f, 0.35f, 0.2f},
                                                math::vec3{1.0f, 0.75f, 0.25f},
                                                math::vec3{0.4f, 1.0f, 0.3f},
                                                math::vec3{0.2f, 0.85f, 1.0f},
                                                math::vec3{0.35f, 0.4f, 1.0f},
                                                math::vec3{0.85f, 0.35f, 1.0f},
                                                math::vec3{1.0f, 0.3f, 0.6f},
                                                math::vec3{1.0f, 1.0f, 0.9f}};

    // A deterministic value in [0, 1) for light @p index and channel
    // @p salt, so every run lays the lights out the same way.
    float hash01(int index, int salt)
    {
        auto value = static_cast<unsigned int>(index) * 747796405u + static_cast<unsigned int>(salt) * 2891336453u;
        value ^= value >> 16;
        value *= 0x7feb352du;
        value ^= value >> 15;
        value *= 0x846ca68bu;
        value ^= value >> 16;
        return static_cast<float>(value & 0xFFFFFFu) / static_cast<float>(0x1000000u);
    }

    // Moves every light on its own path: the point lights circle a centre
    // of their own and bob, the spot lights swing their beam around the
    // vertical.
    struct light_swarm final : runtime::behavior
    {
        struct mover
        {
            runtime::node* node{nullptr};
            math::vec3 centre{};
            float radius{0.0f};
            float speed{0.0f};
            float phase{0.0f};
            bool spot{false};
        };

        void add(const mover& light)
        {
            m_movers.push_back(light);
        }

        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            for (const mover& light : m_movers)
            {
                const float angle = light.phase + light.speed * m_time;
                if (light.spot)
                {
                    // A beam pointing down, tilted by its radius and swung
                    // around the vertical.
                    const math::vec3 aim =
                        light.centre +
                        math::vec3{std::cos(angle) * light.radius, std::sin(angle) * light.radius, -1.0f};
                    light.node->look_at(aim);
                }
                else
                {
                    const math::vec3 offset{std::cos(angle) * light.radius,
                                            std::sin(angle) * light.radius,
                                            0.4f * std::sin(angle * 1.7f + light.phase)};
                    light.node->transform.set_position(light.centre + offset);
                }
            }
        }

    private:
        std::vector<mover> m_movers;
        float m_time{0.0f};
    };

    // Owns the demo's materials for as long as the meshes drawing with them.
    struct material_owner final : runtime::behavior
    {
        rendering_engine::standard_material* make(const assets::color& base, float roughness, float metalness)
        {
            auto material = services().renderer->create_standard_material();
            material->set_base_color(base);
            material->set_roughness(roughness);
            material->set_metalness(metalness);
            m_materials.push_back(std::move(material));
            return m_materials.back().get();
        }

    private:
        std::vector<std::unique_ptr<rendering_engine::standard_material>> m_materials;
    };
} // namespace

GAME_MODULE(many_lights_demo)
{
    runtime::node& demo = scene.create_node("many_lights_demo");
    auto* materials = runtime::add_behavior<material_owner>(demo);
    auto* swarm = runtime::add_behavior<light_swarm>(demo);
    if (materials == nullptr || swarm == nullptr)
    {
        return;
    }
    auto& cache = *services.assets;

    // The hall: a floor, a grid of pillars and a sphere between each four.
    rendering_engine::standard_material* floor_material =
        materials->make(assets::color{150, 150, 155, 255}, 0.45f, 0.0f);
    rendering_engine::standard_material* pillar_material =
        materials->make(assets::color{200, 195, 185, 255}, 0.6f, 0.0f);
    rendering_engine::standard_material* ball_material =
        materials->make(assets::color{220, 220, 225, 255}, 0.25f, 0.8f);

    runtime::node& ground = scene.create_node("floor", &demo);
    ground.transform.set_position(hall_centre - math::vec3{floor_margin * 0.5f, 0.0f, 0.0f});
    ground.add_component(runtime::mesh_component{floor_material,
                                                 cache.get_or_create_mesh(assets::mesh_generators::plane{
                                                     .width = hall_length + floor_margin, .height = hall_width})});

    auto pillar_mesh =
        cache.get_or_create_mesh(assets::mesh_generators::box{.width = 0.8f, .height = 0.8f, .depth = 3.0f});
    auto ball_mesh = cache.get_or_create_mesh(assets::mesh_generators::sphere{});
    constexpr int pillars_x = 8;
    constexpr int pillars_y = 6;
    constexpr float spacing = 6.0f;
    for (int ix = 0; ix < pillars_x; ++ix)
    {
        for (int iy = 0; iy < pillars_y; ++iy)
        {
            const float x = 3.0f + spacing * static_cast<float>(ix);
            const float y = spacing * (static_cast<float>(iy) - static_cast<float>(pillars_y - 1) * 0.5f);
            runtime::node& pillar = scene.create_node({}, &demo);
            pillar.transform.set_position(math::vec3{x, y, floor_height + 1.5f});
            pillar.add_component(runtime::mesh_component{pillar_material, pillar_mesh});
            if (ix + 1 < pillars_x && iy + 1 < pillars_y)
            {
                runtime::node& ball = scene.create_node({}, &demo);
                ball.transform.set_position(math::vec3{x + spacing * 0.5f, y + spacing * 0.5f, floor_height + 0.6f});
                ball.transform.set_scale(math::vec3{0.6f, 0.6f, 0.6f});
                ball.add_component(runtime::mesh_component{ball_material, ball_mesh});
            }
        }
    }

    auto ambient = std::make_unique<rendering_engine::ambient_light>();
    ambient->intensity = 0.04f;
    scene.create_node("ambient", &demo).add_component(runtime::light_component{std::move(ambient)});

    // Point lights a little above the floor, each circling a centre of its
    // own somewhere in the hall.
    for (int i = 0; i < point_light_count; ++i)
    {
        auto light = std::make_unique<rendering_engine::point_light>();
        light->color = palette[static_cast<size_t>(i) % palette.size()];
        light->intensity = 3.0f + 3.0f * hash01(i, 0);
        light->range = 3.5f + 2.5f * hash01(i, 1);
        runtime::node& holder = scene.create_node({}, &demo);
        holder.add_component(runtime::light_component{std::move(light)});

        light_swarm::mover mover{};
        mover.node = &holder;
        mover.centre = math::vec3{
            hall_length * hash01(i, 2), hall_width * (hash01(i, 3) - 0.5f), floor_height + 0.5f + 1.5f * hash01(i, 4)};
        mover.radius = 0.5f + 2.0f * hash01(i, 5);
        mover.speed = (hash01(i, 6) < 0.5f ? -1.0f : 1.0f) * (0.3f + 0.7f * hash01(i, 7));
        mover.phase = math::two_pi * hash01(i, 8);
        swarm->add(mover);
    }

    // Spot lights hung in rows under the ceiling, beams sweeping the floor.
    for (int i = 0; i < spot_light_count; ++i)
    {
        auto light = std::make_unique<rendering_engine::spot_light>();
        light->color = palette[static_cast<size_t>(i + 3) % palette.size()];
        light->intensity = 12.0f;
        light->range = 9.0f;
        light->outer_angle = 0.45f;
        light->inner_angle = 0.3f;
        runtime::node& holder = scene.create_node({}, &demo);
        // Ten spots to a row, four rows across the hall.
        const int column = i % 10;
        const int row = i / 10;
        const float x = 1.5f + (hall_length - 3.0f) * (static_cast<float>(column) + 0.5f) / 10.0f;
        const float y = hall_width * (static_cast<float>(row) + 0.5f) / 4.0f - hall_width * 0.5f;
        const math::vec3 position{x, y, floor_height + 6.0f};
        holder.transform.set_position(position);
        holder.add_component(runtime::light_component{std::move(light)});

        light_swarm::mover mover{};
        mover.node = &holder;
        mover.centre = position;
        mover.radius = 0.4f + 0.4f * hash01(i, 9);
        mover.speed = 0.6f + 0.6f * hash01(i, 10);
        mover.phase = math::two_pi * hash01(i, 11);
        mover.spot = true;
        swarm->add(mover);
    }
}
